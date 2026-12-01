#include "console.h"
#include "stm32f446xx.h"
#include "queue.h"
#include "acquisition.h"
#include "supervisor.h"
#include "fault.h"
#include <string.h>

enum { RX_SIZE = 128, TX_SIZE = 1024, RX_GAP = 256 };
static StaticQueue_t rx_queue;
static uint8_t rx_storage[RX_SIZE * sizeof(uint16_t)];
static QueueHandle_t rx;
static uint8_t tx[TX_SIZE];
static volatile unsigned tx_head, tx_tail;
static volatile uint32_t rx_full, uart_errors, tx_dropped, cli_beat;
static bool rx_desync;

typedef struct { char bytes[160]; size_t n; } line_t;
static void append(line_t *line, const char *text)
{
    while (*text && line->n < sizeof line->bytes) line->bytes[line->n++] = *text++;
}
static void number(line_t *line, uint32_t value, unsigned base)
{
    static const char digits[] = "0123456789abcdef";
    char reverse[10];
    unsigned n = 0;
    do {
        reverse[n++] = digits[value % base];
        value /= base;
    } while (value);
    while (n && line->n < sizeof line->bytes) line->bytes[line->n++] = reverse[--n];
}
static void field(line_t *line, const char *name, uint32_t v)
{
    if (line->n) append(line, " ");
    append(line, name);
    append(line, "=");
    number(line, v, 10);
}
static void hexfield(line_t *line, const char *name, uint32_t v)
{
    if (line->n) append(line, " ");
    append(line, name);
    append(line, "=0x");
    number(line, v, 16);
}
static void send_line(line_t *line)
{
    /* CLI is the only producer. Its unpublished bytes can be filled while the
     * USART consumes older bytes. Publish head and enable TXE together. */
    unsigned head = tx_head;
    unsigned free_bytes = (tx_tail - head - 1U) & (TX_SIZE - 1U);
    if (line->n + 2U > free_bytes) {
        tx_dropped++;
    } else {
        for (size_t i = 0; i < line->n; i++) {
            tx[head] = line->bytes[i];
            head = (head + 1U) & (TX_SIZE - 1U);
        }
        tx[head] = '\r';
        head = (head + 1U) & (TX_SIZE - 1U);
        tx[head] = '\n';
        taskENTER_CRITICAL();
        __DMB();
        tx_head = (head + 1U) & (TX_SIZE - 1U);
        USART2->CR1 |= USART_CR1_TXEIE;
        taskEXIT_CRITICAL();
    }
    line->n = 0;
}
static void say(const char *text)
{
    line_t line = {0};
    append(&line, text);
    send_line(&line);
}

void console_start(void)
{
    rx = xQueueCreateStatic(RX_SIZE, sizeof(uint16_t), rx_storage, &rx_queue);
    configASSERT(rx);
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    (void)RCC->AHB1ENR;
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;
    GPIOA->MODER = (GPIOA->MODER & ~(0xFU << 4)) | (0xAU << 4);
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(0xFFU << 8)) | (0x77U << 8);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~(0xFU << 4)) | (1U << 6);
    USART2->CR1 = 0;
    USART2->CR2 = 0;
    USART2->CR3 = 0;
    USART2->BRR = (configCPU_CLOCK_HZ + 57600UL) / 115200UL;
    (void)USART2->SR;
    (void)USART2->DR;
    NVIC_ClearPendingIRQ(USART2_IRQn);
    NVIC_SetPriority(USART2_IRQn, 7U);
    NVIC_EnableIRQ(USART2_IRQn);
    USART2->CR1 = USART_CR1_UE | USART_CR1_RE | USART_CR1_TE | USART_CR1_RXNEIE;
}

void USART2_IRQHandler(void)
{
    BaseType_t wake = pdFALSE;
    uint32_t status = USART2->SR;
    uint32_t errors = status & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE);
    if ((status & USART_SR_RXNE) || errors) {
        uint16_t value = (uint8_t)USART2->DR; /* SR then DR clears errors. */
        if (errors) {
            uart_errors++;
            rx_desync = true;
        } else if (!rx_desync || value == '\n' || value == '\r') {
            if (rx_desync) value = RX_GAP;
            if (xQueueSendFromISR(rx, &value, &wake) == pdPASS) {
                rx_desync = false;
            } else {
                rx_full++;
                rx_desync = true;
            }
        }
    }
    if ((status & USART_SR_TXE) && (USART2->CR1 & USART_CR1_TXEIE)) {
        if (tx_tail != tx_head) {
            USART2->DR = tx[tx_tail];
            tx_tail = (tx_tail + 1U) & (TX_SIZE - 1U);
        } else {
            USART2->CR1 &= ~USART_CR1_TXEIE;
        }
    }
    portYIELD_FROM_ISR(wake);
    __DSB();
}

static void command(const char *cmd)
{
    line_t line = {0};
    acquisition_stats_t adc;
    supervisor_status_t health;
    acquisition_snapshot(&adc);
    supervisor_status(&health);
    if (!strcmp(cmd, "help")) {
        say("help status errors log stacks fault reset stall");
    } else if (!strcmp(cmd, "status")) {
        hexfield(&line, "vectors", SCB->VTOR);
        field(&line, "healthy_confirmed", health.confirmed);
        field(&line, "ticks", xTaskGetTickCount());
        field(&line, "awake_permille", health.awake_permille);
        send_line(&line);
        field(&line, "blocks", adc.blocks);
        field(&line, "min", adc.minimum);
        field(&line, "mean", adc.mean);
        field(&line, "max", adc.maximum);
        field(&line, "dsp_max_us", adc.max_dsp_us);
        field(&line, "irq_gap_max_us", adc.max_irq_gap_us);
        send_line(&line);
        field(&line, "confirm_gaps", health.gaps);
        field(&line, "pause_us", health.gap_us);
        hexfield(&line, "reset_flags", health.reset_flags);
        send_line(&line);
    } else if (!strcmp(cmd, "errors")) {
        hexfield(&line, "health_mask", health.faults);
        field(&line, "drops", adc.dropped);
        field(&line, "dma", adc.dma_errors);
        field(&line, "irq_timing", adc.timing_faults);
        field(&line, "rx_full", rx_full);
        field(&line, "uart", uart_errors);
        field(&line, "tx_lines_lost", tx_dropped);
        send_line(&line);
    } else if (!strcmp(cmd, "stacks")) {
        field(&line, "sensor_words", uxTaskGetStackHighWaterMark(sensor_handle));
        field(&line, "health_words", uxTaskGetStackHighWaterMark(supervisor_handle));
        field(&line, "cli_words", uxTaskGetStackHighWaterMark(cli_handle));
        field(&line, "idle_words", uxTaskGetStackHighWaterMark(xTaskGetIdleTaskHandle()));
        send_line(&line);
    } else if (!strcmp(cmd, "log")) {
        static const char *const labels[] = {"reset", "confirmed", "health_failure", "stall"};
        app_event_t events[EVENT_CAPACITY];
        unsigned count = supervisor_log(events);
        for (unsigned i = 0; i < count; i++) {
            field(&line, "tick", events[i].tick);
            append(&line, " ");
            append(&line, labels[events[i].kind]);
            hexfield(&line, "arg", events[i].arg);
            send_line(&line);
        }
    } else if (!strcmp(cmd, "fault")) {
        fault_snapshot_t fault;
        if (fault_read(&fault)) {
            hexfield(&line, "pc", fault.pc);
            hexfield(&line, "lr", fault.lr);
            hexfield(&line, "cfsr", fault.cfsr);
            hexfield(&line, "hfsr", fault.hfsr);
            send_line(&line);
        } else say("no retained HardFault");
    } else if (!strcmp(cmd, "reset")) {
        NVIC_SystemReset();
    } else if (!strcmp(cmd, "stall")) {
        supervisor_stall();
        say("acquisition stopped for watchdog test");
    } else {
        say("unknown command; type help");
    }
}

void console_task(void *unused)
{
    (void)unused;
    char buffer[40];
    unsigned used = 0;
    bool bad = false;
    say("SENTINEL telemetry ready; type help");
    for (;;) {
        uint16_t c;
        cli_beat++;
        if (xQueueReceive(rx, &c, pdMS_TO_TICKS(25)) != pdTRUE) continue;
        if (c == RX_GAP) {
            bad = false;
            used = 0;
            say("input lost; repeat command");
        } else if (c == '\n' || c == '\r') {
            if (bad) say("invalid command line");
            else if (used) {
                buffer[used] = '\0';
                command(buffer);
            }
            used = 0;
            bad = false;
        } else if (c == 8 || c == 127) {
            if (used) used--;
        } else if (c < 32 || c > 126 || used + 1 >= sizeof buffer) {
            bad = true;
        } else buffer[used++] = (char)c;
    }
}

uint32_t console_progress(void)
{
    return cli_beat;
}

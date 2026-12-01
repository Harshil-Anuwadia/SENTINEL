#include "stm32f446xx.h"
#include "FreeRTOS.h"
#include "task.h"
#include "acquisition.h"
#include "console.h"
#include "health_policy.h"
#include "supervisor.h"
#include "boot_api.h"

static StaticTask_t sensor_tcb, supervisor_tcb, cli_tcb, idle_tcb;
static StackType_t sensor_stack[256], supervisor_stack[384], cli_stack[512];
static StackType_t idle_stack[configMINIMAL_STACK_SIZE];
TaskHandle_t sensor_handle, supervisor_handle, cli_handle;
static volatile uint32_t sleep_us;
static volatile bool inject_stall;
static supervisor_status_t state;
static app_event_t events[EVENT_CAPACITY];
static unsigned event_next, event_count;

void app_halt(void)
{
    __disable_irq();
    for (;;) __NOP(); /* Leave the inherited independent watchdog running. */
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    (void)name;
    app_halt();
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack, uint32_t *depth)
{
    *tcb = &idle_tcb;
    *stack = idle_stack;
    *depth = configMINIMAL_STACK_SIZE;
}

void vApplicationIdleHook(void)
{
    /* A masked but enabled NVIC interrupt wakes WFI. Take both timestamps
     * before letting its ISR run so ISR service counts as awake time. */
    __disable_irq();
    uint32_t before = TIM5->CNT;
    __DSB();
    __WFI();
    __NOP(); __NOP(); __NOP(); /* ES0298 §2.2.3. */
    sleep_us += TIM5->CNT - before;
    __enable_irq();
}

static void log_event(unsigned kind, uint32_t arg)
{
    taskENTER_CRITICAL();
    events[event_next] = (app_event_t){ xTaskGetTickCount(), arg, kind };
    event_next = (event_next + 1U) % EVENT_CAPACITY;
    if (event_count < EVENT_CAPACITY) event_count++;
    taskEXIT_CRITICAL();
}

unsigned supervisor_log(app_event_t *out)
{
    taskENTER_CRITICAL();
    unsigned count = event_count;
    unsigned first = (event_next + EVENT_CAPACITY - count) % EVENT_CAPACITY;
    for (unsigned i = 0; i < count; i++) out[i] = events[(first + i) % EVENT_CAPACITY];
    taskEXIT_CRITICAL();
    return count;
}

void supervisor_status(supervisor_status_t *out)
{
    taskENTER_CRITICAL();
    *out = state;
    taskEXIT_CRITICAL();
}

void supervisor_stall(void)
{
    inject_stall = true;
    TIM2->CR1 = 0;
    log_event(EVENT_STALL, 0);
}

static void supervisor_task(void *unused)
{
    (void)unused;
    console_start();
    acquisition_start(sensor_handle);
    log_event(EVENT_RESET, state.reset_flags);
    uint32_t last_blocks = 0, last_cli = 0, good_windows = 0;
    uint32_t last_wall = TIM5->CNT, last_sleep = sleep_us;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(100));
        acquisition_stats_t acq;
        acquisition_snapshot(&acq);
        uint32_t cli = console_progress();
        uint32_t flags = health_progress(acq.blocks, last_blocks, cli, last_cli);
        flags |= acquisition_faults();
        if (inject_stall) flags |= HEALTH_INJECTED;
#if defined(SENTINEL_TEST_FAIL_TRIAL) && SENTINEL_TEST_FAIL_TRIAL
        flags |= HEALTH_INJECTED;
#endif
        last_blocks = acq.blocks;
        last_cli = cli;
        uint32_t now = TIM5->CNT, asleep = sleep_us;
        uint32_t wall = now - last_wall, slept = asleep - last_sleep;
        if (wall && wall < 1000000U) {
            uint32_t awake = slept < wall ? wall - slept : 0;
            state.awake_permille = 1000U * awake / wall;
        }
        last_wall = now;
        last_sleep = asleep;
        if (flags && !state.faults) log_event(EVENT_HEALTH_FAILURE, flags);
        state.faults |= flags;
        if (state.faults) continue;
        if (!state.confirmed && ++good_windows >= 3) {
            uint32_t start = TIM5->CNT;
            acquisition_pause();
            uint32_t stop_faults = acquisition_faults();
            if (stop_faults) {
                state.faults |= stop_faults;
                log_event(EVENT_HEALTH_FAILURE, stop_faults);
                continue;
            }
            bool ok = boot_confirm_running();
            if (!ok) {
                state.faults |= HEALTH_CONFIRM_ERROR;
                log_event(EVENT_HEALTH_FAILURE, HEALTH_CONFIRM_ERROR);
                continue;
            }
            acquisition_start(sensor_handle);
            state.gaps++;
            state.gap_us = TIM5->CNT - start;
            state.confirmed = true;
            log_event(EVENT_CONFIRMED, state.gap_us);
            /* A nearly full journal takes longer to scan. Give acquisition a
             * complete window after the intentional pause before judging it. */
            wake = xTaskGetTickCount();
            last_wall = TIM5->CNT;
            last_sleep = sleep_us;
            last_cli = console_progress();
        }
        if (state.confirmed) {
            watchdog_feed();
            GPIOA->ODR ^= 1U << 5; /* LD2 changes state each healthy 100 ms. */
        }
    }
}

int main(void)
{
    /* Four implemented priority bits, all assigned to preemption. */
    NVIC_SetPriorityGrouping(0U);
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    (void)RCC->AHB1ENR;
    GPIOA->MODER = (GPIOA->MODER & ~(3U << 10)) | (1U << 10);
    GPIOA->BSRR = 1U << 21;
    RCC->APB1ENR |= RCC_APB1ENR_TIM5EN;
    (void)RCC->APB1ENR;
    RCC->APB1LPENR |= RCC_APB1LPENR_TIM5LPEN;
    TIM5->PSC = configCPU_CLOCK_HZ / 1000000U - 1U;
    TIM5->ARR = UINT32_MAX;
    TIM5->EGR = TIM_EGR_UG;
    TIM5->CR1 = TIM_CR1_CEN;
    state.reset_flags = RCC->CSR & 0xFE000000U;
    RCC->CSR |= RCC_CSR_RMVF;
    sensor_handle = xTaskCreateStatic(acquisition_task, "sensor", 256, NULL, 3, sensor_stack, &sensor_tcb);
    cli_handle = xTaskCreateStatic(console_task, "cli", 512, NULL, 2, cli_stack, &cli_tcb);
    supervisor_handle = xTaskCreateStatic(supervisor_task, "supervisor", 384, NULL, 4, supervisor_stack, &supervisor_tcb);
    configASSERT(sensor_handle && cli_handle && supervisor_handle);
    vTaskStartScheduler();
    app_halt();
}

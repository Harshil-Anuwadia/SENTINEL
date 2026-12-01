#include "acquisition.h"
#include "health_policy.h"
#include "dma_guard.h"
#include "stm32f446xx.h"

#define DMA_ERRORS (DMA_LISR_DMEIF0 | DMA_LISR_TEIF0 | DMA_LISR_FEIF0)
#define CLEAR_STREAM0 (DMA_LIFCR_CTCIF0 | DMA_LIFCR_CHTIF0 | DMA_LIFCR_CDMEIF0 | DMA_LIFCR_CTEIF0 | DMA_LIFCR_CFEIF0)

static volatile uint16_t samples[2][BLOCK_SAMPLES] __attribute__((aligned(4)));
static TaskHandle_t dsp;
static volatile uint32_t sequence, epoch, epoch_first_seq, last_irq_us, last_active;
static volatile acquisition_stats_t stats;

void acquisition_pause(void)
{
    TIM2->CR1 = 0;                /* Stop new conversions before touching DMA. */
    ADC1->CR2 = 0;
    NVIC_DisableIRQ(DMA2_Stream0_IRQn);
    DMA2_Stream0->CR &= ~DMA_SxCR_EN;
    while (DMA2_Stream0->CR & DMA_SxCR_EN) { }
    DMA2->LIFCR = CLEAR_STREAM0;
    NVIC_ClearPendingIRQ(DMA2_Stream0_IRQn);
    epoch_first_seq = sequence;
    epoch++;
}

void acquisition_start(TaskHandle_t consumer)
{
    dsp = consumer;
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_DMA2EN;
    (void)RCC->AHB1ENR;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;
    acquisition_pause();

    GPIOA->MODER |= 3U;           /* PA0 = Arduino A0 = ADC1_IN0. */
    GPIOA->PUPDR &= ~15U;
    /* A1/PA1, AF1 = TIM2_CH2. This output exposes the trigger clock. */
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(15U << 4)) | (1U << 4);
    GPIOA->MODER = (GPIOA->MODER & ~(3U << 2)) | (2U << 2);
    TIM2->PSC = 0;
    TIM2->ARR = configCPU_CLOCK_HZ / SAMPLE_RATE - 1U;
    TIM2->CR2 = 0;
    TIM2->CCER = 0;
    TIM2->CCMR1 = TIM_CCMR1_OC2M_2 | TIM_CCMR1_OC2M_1 | TIM_CCMR1_OC2PE;
    TIM2->CCR2 = (TIM2->ARR + 1U) / 2U; /* PWM mode 1, active high for 800 counts. */
    TIM2->CCER = TIM_CCER_CC2E;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0;
    TIM2->CR2 = TIM_CR2_MMS_1;   /* Update event drives TRGO. */

    ADC123_COMMON->CCR = 0;       /* Independent ADCs, APB2 / 2 = 8 MHz. */
    ADC1->CR1 = 0;                /* 12 bits, one regular conversion. */
    ADC1->SMPR2 = ADC_SMPR2_SMP0_2; /* SMP=100: 84 sampling cycles. */
    ADC1->SQR1 = 0;
    ADC1->SQR3 = 0;
    ADC1->SR = 0;
    DMA2_Stream0->PAR = (uint32_t)(uintptr_t)&ADC1->DR;
    DMA2_Stream0->M0AR = (uint32_t)(uintptr_t)&samples[0][0];
    DMA2_Stream0->M1AR = (uint32_t)(uintptr_t)&samples[1][0];
    DMA2_Stream0->NDTR = BLOCK_SAMPLES;
    DMA2_Stream0->FCR = 0;       /* Direct mode. Single halfword per request. */
    DMA2_Stream0->CR = DMA_SxCR_DBM | DMA_SxCR_CIRC | DMA_SxCR_MINC |
        DMA_SxCR_MSIZE_0 | DMA_SxCR_PSIZE_0 | DMA_SxCR_PL_1 |
        DMA_SxCR_TCIE | DMA_SxCR_TEIE | DMA_SxCR_DMEIE;
    last_active = 0;
    NVIC_SetPriority(DMA2_Stream0_IRQn, 6);
    NVIC_EnableIRQ(DMA2_Stream0_IRQn);
    DMA2_Stream0->CR |= DMA_SxCR_EN;
    ADC1->CR2 = ADC_CR2_ADON | ADC_CR2_DMA | ADC_CR2_DDS |
                ADC_CR2_EXTEN_0 | ADC_CR2_EXTSEL_1 | ADC_CR2_EXTSEL_2;
    /* First trigger comes 100 us later, after ADC startup stabilization. */
    last_irq_us = TIM5->CNT;
    TIM2->CR1 = TIM_CR1_CEN;
}

void DMA2_Stream0_IRQHandler(void)
{
    uint32_t flags = DMA2->LISR;
    /* Clear only flags observed at entry. A later TC must remain pending. */
    DMA2->LIFCR = flags & CLEAR_STREAM0;
    if (flags & DMA_ERRORS) {
        stats.dma_errors++;
        TIM2->CR1 = 0;
    }
    if (flags & DMA_LISR_TCIF0) {
        uint32_t now = TIM5->CNT;
        uint32_t gap = now - last_irq_us;
        uint32_t active = (DMA2_Stream0->CR & DMA_SxCR_CT) != 0U;
        if (dma_timing_suspect(last_active, active, gap)) {
            stats.timing_faults++; /* Sticky TC cannot count coalesced completions. */
        }
        last_active = active;
        last_irq_us = now;
        if (gap > stats.max_irq_gap_us) stats.max_irq_gap_us = gap;
        sequence++;
        BaseType_t wake = pdFALSE;
        vTaskNotifyGiveFromISR(dsp, &wake);
        portYIELD_FROM_ISR(wake);
    }
    __DSB();
}

static bool snapshot_valid(uint32_t seq, uint32_t active, uint32_t elapsed)
{
    uint32_t now_active = (DMA2_Stream0->CR & DMA_SxCR_CT) != 0U;
    bool pending = (DMA2->LISR & (DMA_LISR_TCIF0 | DMA_ERRORS)) != 0U;
    return dma_window_valid(seq, sequence, active, now_active, pending, elapsed);
}

void acquisition_task(void *unused)
{
    (void)unused;
    uint32_t seen = 0, seen_epoch = 0;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        taskENTER_CRITICAL();
        uint32_t seq = sequence;
        uint32_t active = last_active;
        uint32_t read_epoch = epoch;
        if (read_epoch != seen_epoch) {
            /* A planned restart invalidates unconsumed data from the old run. */
            seen_epoch = read_epoch;
            seen = epoch_first_seq;
        }
        if (seq == seen) {
            taskEXIT_CRITICAL();
            continue;
        }
        stats.dropped += seq - seen - 1U;
        seen = seq;
        bool current = snapshot_valid(seq, active, 0);
        uint32_t start = TIM5->CNT;
        taskEXIT_CRITICAL();

        uint16_t low = UINT16_MAX, high = 0;
        uint32_t sum = 0;
        if (current) {
            const volatile uint16_t *bank = samples[active ^ 1U];
            for (unsigned i = 0; i < BLOCK_SAMPLES; i++) {
                uint16_t v = bank[i];
                if (v < low) low = v;
                if (v > high) high = v;
                sum += v;
            }
        }

        taskENTER_CRITICAL();
        __DMB();
        uint32_t elapsed = TIM5->CNT - start;
        if (read_epoch == epoch) {
            if (current && snapshot_valid(seq, active, elapsed)) {
                stats.mean = (uint16_t)(sum / BLOCK_SAMPLES);
                stats.minimum = low;
                stats.maximum = high;
                stats.blocks++;
                if (elapsed > stats.max_dsp_us) stats.max_dsp_us = elapsed;
            } else {
                stats.dropped++;
            }
        }
        taskEXIT_CRITICAL();
    }
}

void acquisition_snapshot(acquisition_stats_t *out)
{
    taskENTER_CRITICAL();
    *out = stats;
    taskEXIT_CRITICAL();
}

uint32_t acquisition_faults(void)
{
    uint32_t result = 0;
    if (stats.dropped) result |= HEALTH_BLOCK_LOSS;
    if (stats.dma_errors) result |= HEALTH_DMA_ERROR;
    if (stats.timing_faults) result |= HEALTH_IRQ_TIMING;
    if (ADC1->SR & ADC_SR_OVR) result |= HEALTH_ADC_OVERRUN;
    return result;
}

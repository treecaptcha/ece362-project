#include "scope.h"

#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "pico/time.h"

uint32_t scope_capture(uint32_t rate_hz, uint16_t samples[SCOPE_SAMPLE_COUNT]) {
  if (rate_hz < SCOPE_MIN_RATE_HZ || rate_hz > SCOPE_MAX_RATE_HZ)
    return 0;

  int channel = dma_claim_unused_channel(false);
  if (channel < 0)
    return 0;

  adc_init();
  adc_gpio_init(40);
  adc_select_input(0);
  adc_fifo_setup(true, true, 1, true, false);
  const uint32_t adc_clock = clock_get_hz(clk_adc);
  float interval = (float)adc_clock / rate_hz;
  if (interval < 96.0f)
    interval = 96.0f;
  adc_set_clkdiv(interval - 1.0f);
  const uint32_t divider_units = adc_hw->div + 256;
  const uint32_t actual_rate = (uint32_t)(((uint64_t)adc_clock * 256 + divider_units / 2) / divider_units);

  dma_channel_config_t config = dma_channel_get_default_config((unsigned int)channel);
  channel_config_set_transfer_data_size(&config, DMA_SIZE_16);
  channel_config_set_read_increment(&config, false);
  channel_config_set_write_increment(&config, true);
  channel_config_set_dreq(&config, DREQ_ADC);
  dma_channel_configure((unsigned int)channel, &config, samples, &adc_hw->fifo, SCOPE_SAMPLE_COUNT, true);
  adc_run(true);

  absolute_time_t deadline = make_timeout_time_ms(650);
  while (dma_channel_is_busy((unsigned int)channel) && !time_reached(deadline))
    tight_loop_contents();

  adc_run(false);
  bool timed_out = dma_channel_is_busy((unsigned int)channel);
  if (timed_out)
    dma_channel_abort((unsigned int)channel);
  adc_fifo_drain();
  adc_fifo_setup(false, false, 0, false, false);
  dma_channel_unclaim((unsigned int)channel);

  if (timed_out)
    return 0;
  for (unsigned int index = 0; index < SCOPE_SAMPLE_COUNT; ++index) {
    if (samples[index] > 4095)
      return 0; // FIFO conversion error flag.
  }
  return actual_rate;
}

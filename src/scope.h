#ifndef ECE362_SCOPE_H
#define ECE362_SCOPE_H

#include <stdint.h>

enum {
  SCOPE_SAMPLE_COUNT = 512,
  SCOPE_MIN_RATE_HZ = 1000,
  SCOPE_MAX_RATE_HZ = 500000
};

// Capture one block from J13 pin 1 (ADC0). Return the effective rate, or zero on failure.
uint32_t scope_capture(uint32_t rate_hz, uint16_t samples[SCOPE_SAMPLE_COUNT]);

#endif

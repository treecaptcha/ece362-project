#ifndef VISA_H
#define VISA_H

#include <stdbool.h>

// J9 USB CDC mock instrument, opened by the host as a VISA serial resource.
// Send one ASCII command ending in LF (CRLF also accepted), then read one
// LF-terminated response. START <bus configuration> arms capture and
// returns the first batch. PROTOCOL? drains more records. STOP disarms.
// Configurations: UART <baud> <bits> <N/E/O> <stops>, I2C,
// or SPI <CPOL> <CPHA> <M/L> [W4–W16]. SPI defaults to W8.
// SEND <bus configuration> [I2C address in hex] <1–16 hex bytes> writes a transfer.
// TRANSFER <clock Hz> <I2C read length, or 0 for SPI> <bus configuration>
// [I2C address in hex] [hex values] uses the selected master clock.
// SPI values are whole words. UART and I2C values are bytes.
// Replies are OK <written count> [received hex values], or ERR with a reason.
// SCOPE? <samples/second> returns one block of raw ADC0 samples and scaling metadata.
bool visa_init(void);
void visa_poll(void);

#endif

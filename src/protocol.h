#ifndef ECE362_PROTOCOL_H
#define ECE362_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  BUS_NONE,
  BUS_UART,
  BUS_I2C,
  BUS_SPI
} protocol_bus_t;

typedef struct {
  uint32_t baud;
  uint32_t clock_hz;
  uint8_t data_bits;
  uint8_t stop_bits;
  uint8_t spi_word_bits;
  char parity;
  bool cpol;
  bool cpha;
  bool lsb_first;
} protocol_config_t;

typedef struct {
  uint64_t tick;
  int32_t value; // -1 marks a bus event without a data value.
  const char *status;
} protocol_record_t;

void protocol_stop(void);
void protocol_start(protocol_bus_t bus, const protocol_config_t *config);
protocol_bus_t protocol_active(void);
void protocol_service(void);
size_t protocol_read(protocol_record_t *records, size_t capacity, unsigned int *dropped, bool *more);
int protocol_send(protocol_bus_t bus, const protocol_config_t *config,
                  uint8_t address, const uint8_t *data, size_t length,
                  uint8_t *received, size_t read_length);
int protocol_spi_transfer(const protocol_config_t *config, const uint16_t *words,
                          uint16_t *received, size_t length);

#endif

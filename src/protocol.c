#include "protocol.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/spi.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "pico/time.h"

// J8 pins 5, 7, 6, and 8 respectively. The connectors share one bus at a time.
enum {
  UART_TX = 16, UART_RX = 17,
  I2C_SDA = 16, I2C_SCL = 17,
  SPI_MISO = 16, SPI_CS = 17, SPI_SCK = 18, SPI_MOSI = 19,
  RECORD_CAPACITY = 512,
  CAPTURE_LEASE_US = 3000000
};

static volatile protocol_bus_t active;
static protocol_config_t settings;
static uint64_t started_at;
static uint64_t lease_until;
static protocol_record_t queue[RECORD_CAPACITY];
static unsigned int head, tail, lost;
static uint8_t bit_count;
static uint16_t first_word, second_word;
static bool transaction;
static bool address_byte;

static void record(int32_t value, const char *status) {
  unsigned int next = (head + 1) % RECORD_CAPACITY;
  if (next == tail) {
    ++lost;
    return;
  }
  queue[head] = (protocol_record_t){time_us_64() - started_at, value, status};
  head = next;
}

static void uart_receive(void) {
  while (uart_is_readable(uart0)) {
    uint32_t data = uart_get_hw(uart0)->dr;
    const char *status = data & UART_UARTDR_OE_BITS ? "overrun"
                       : data & UART_UARTDR_BE_BITS ? "break"
                       : data & UART_UARTDR_PE_BITS ? "parity"
                       : data & UART_UARTDR_FE_BITS ? "framing" : "ok";
    record((uint8_t)data, status);
  }
}

static void bus_edge(unsigned int gpio, uint32_t events) {
  uint32_t levels = gpio_get_all();
  if (active == BUS_I2C) {
    if (gpio == I2C_SDA && (levels & (1u << I2C_SCL))) {
      if ((events & GPIO_IRQ_EDGE_FALL) && !(levels & (1u << I2C_SDA))) {
        record(-1, transaction ? "REPEATED START" : "START");
        transaction = true;
        address_byte = true;
        bit_count = 0;
        first_word = 0;
      } else if ((events & GPIO_IRQ_EDGE_RISE) && transaction) {
        record(-1, "STOP");
        transaction = false;
      }
    } else if (gpio == I2C_SCL && transaction) {
      bool sda = levels & (1u << I2C_SDA);
      if (bit_count == 8) {
        const char *status = sda ? "NACK" : "ACK";
        if (address_byte)
          status = first_word & 1u ? (sda ? "read address NACK" : "read address ACK")
                                   : (sda ? "write address NACK" : "write address ACK");
        record(address_byte ? first_word >> 1 : first_word, status);
        address_byte = false;
        first_word = 0;
        bit_count = 0;
      } else {
        first_word = (uint16_t)((first_word << 1) | sda);
        ++bit_count;
      }
    }
  } else if (active == BUS_SPI) {
    if (gpio == SPI_CS) {
      transaction = !(levels & (1u << SPI_CS));
      bit_count = first_word = second_word = 0;
    } else if (transaction && !(levels & (1u << SPI_CS))) {
      unsigned int position = settings.lsb_first ? bit_count : settings.spi_word_bits - 1 - bit_count;
      first_word |= (uint16_t)(((levels >> SPI_MOSI) & 1u) << position);
      second_word |= (uint16_t)(((levels >> SPI_MISO) & 1u) << position);
      if (++bit_count == settings.spi_word_bits) {
        record(first_word, "MOSI");
        record(second_word, "MISO");
        bit_count = first_word = second_word = 0;
      }
    }
  }
}

static void release_pins(void) {
  for (unsigned int pin = 16; pin <= 19; ++pin) {
    gpio_init(pin);
    gpio_disable_pulls(pin);
  }
}

static void configure_uart(const protocol_config_t *config) {
  uart_init(uart0, config->baud);
  uart_set_format(uart0, config->data_bits, config->stop_bits,
                  config->parity == 'E' ? UART_PARITY_EVEN :
                  config->parity == 'O' ? UART_PARITY_ODD : UART_PARITY_NONE);
}

void protocol_stop(void) {
  if (active == BUS_UART) {
    uart_set_irqs_enabled(uart0, false, false);
    irq_set_enabled(UART0_IRQ, false);
    uart_deinit(uart0);
  } else if (active == BUS_I2C || active == BUS_SPI) {
    for (unsigned int pin = 16; pin <= 19; ++pin)
      gpio_set_irq_enabled(pin, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, false);
  }
  release_pins();
  active = BUS_NONE;
}

void protocol_start(protocol_bus_t bus, const protocol_config_t *config) {
  protocol_stop();
  settings = *config;
  head = tail = lost = 0;
  bit_count = first_word = second_word = 0;
  transaction = false;
  started_at = time_us_64();
  lease_until = started_at + CAPTURE_LEASE_US;
  active = bus;

  if (bus == BUS_UART) {
    configure_uart(config);
    gpio_set_function(UART_RX, GPIO_FUNC_UART);
    irq_set_exclusive_handler(UART0_IRQ, uart_receive);
    uart_set_irqs_enabled(uart0, true, false);
    irq_set_enabled(UART0_IRQ, true);
  } else if (bus == BUS_I2C) {
    gpio_set_irq_enabled_with_callback(I2C_SDA, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true, bus_edge);
    gpio_set_irq_enabled(I2C_SCL, GPIO_IRQ_EDGE_RISE, true);
  } else if (bus == BUS_SPI) {
    const bool rising = config->cpol == config->cpha;
    gpio_set_irq_enabled_with_callback(SPI_CS, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true, bus_edge);
    gpio_set_irq_enabled(SPI_SCK, rising ? GPIO_IRQ_EDGE_RISE : GPIO_IRQ_EDGE_FALL, true);
  }
}

protocol_bus_t protocol_active(void) {
  return active;
}

void protocol_service(void) {
  if (active != BUS_NONE && time_us_64() >= lease_until)
    protocol_stop();
}

size_t protocol_read(protocol_record_t *records, size_t capacity, unsigned int *dropped, bool *more) {
  lease_until = time_us_64() + CAPTURE_LEASE_US;
  uint32_t interrupts = save_and_disable_interrupts();
  size_t count = 0;
  while (tail != head && count < capacity) {
    records[count++] = queue[tail];
    tail = (tail + 1) % RECORD_CAPACITY;
  }
  *dropped = lost;
  *more = tail != head;
  lost = 0;
  restore_interrupts(interrupts);
  return count;
}

static uint16_t reverse_word(uint16_t value, unsigned int bits) {
  uint16_t reversed = 0;
  for (unsigned int index = 0; index < bits; ++index) {
    reversed = (uint16_t)((reversed << 1) | (value & 1u));
    value >>= 1;
  }
  return reversed;
}

int protocol_send(protocol_bus_t bus, const protocol_config_t *config,
                  uint8_t address, const uint8_t *data, size_t length,
                  uint8_t *received, size_t read_length) {
  if (active != BUS_NONE)
    return PICO_ERROR_RESOURCE_IN_USE;

  release_pins();
  int count = (int)length;
  if (bus == BUS_UART) {
    configure_uart(config);
    gpio_set_function(UART_TX, GPIO_FUNC_UART);
    uart_write_blocking(uart0, data, length);
    uart_tx_wait_blocking(uart0);
    release_pins();
    uart_deinit(uart0);
  } else if (bus == BUS_I2C) {
    // External pull-ups are required. The I2C peripheral drives open drain.
    i2c_init(i2c0, config->clock_hz);
    gpio_set_function(I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(I2C_SCL, GPIO_FUNC_I2C);
    if (length)
      count = i2c_write_timeout_us(i2c0, address, data, length, read_length != 0, 20000);
    if (count == (int)length && read_length) {
      int read = i2c_read_timeout_us(i2c0, address, received, read_length, false, 20000);
      if (read != (int)read_length)
        count = read < 0 ? read : PICO_ERROR_GENERIC;
    }
    release_pins();
    i2c_deinit(i2c0);
  } else {
    return PICO_ERROR_INVALID_ARG;
  }
  return count;
}

int protocol_spi_transfer(const protocol_config_t *config, const uint16_t *words,
                          uint16_t *received, size_t length) {
  if (active != BUS_NONE)
    return PICO_ERROR_RESOURCE_IN_USE;
  uint16_t tx[16];
  if (!length || length > sizeof(tx) / sizeof(tx[0]))
    return PICO_ERROR_INVALID_ARG;

  release_pins();
  for (size_t index = 0; index < length; ++index)
    tx[index] = config->lsb_first ? reverse_word(words[index], config->spi_word_bits) : words[index];
  spi_init(spi0, config->clock_hz);
  spi_set_format(spi0, config->spi_word_bits, config->cpol ? SPI_CPOL_1 : SPI_CPOL_0,
                 config->cpha ? SPI_CPHA_1 : SPI_CPHA_0, SPI_MSB_FIRST);
  gpio_put(SPI_CS, true);
  gpio_set_dir(SPI_CS, GPIO_OUT);
  gpio_set_function(SPI_SCK, GPIO_FUNC_SPI);
  gpio_set_function(SPI_MOSI, GPIO_FUNC_SPI);
  gpio_set_function(SPI_MISO, GPIO_FUNC_SPI);
  gpio_put(SPI_CS, false);
  busy_wait_us_32(2);
  // Use halfword buffers for the FIFO. The controller's frame size sets the clocks per word.
  int count = spi_write16_read16_blocking(spi0, tx, received, length);
  while (spi_is_busy(spi0))
    tight_loop_contents();
  busy_wait_us_32(2);
  gpio_put(SPI_CS, true);
  release_pins();
  spi_deinit(spi0);
  if (config->lsb_first) {
    for (int index = 0; index < count; ++index)
      received[index] = reverse_word(received[index], config->spi_word_bits);
  }
  return count;
}

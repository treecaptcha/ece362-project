#include "visa.h"
#include "protocol.h"
#include "scope.h"

#include "pico/error.h"

#include <inttypes.h>
#include <string.h>
#include <stdio.h>

#include "pico/stdio/driver.h"
#include "pico/stdio_usb.h"

static char command[128];
static unsigned int command_length;
static bool invalid_command;

static int hex_value(char byte) {
  if (byte >= '0' && byte <= '9') return byte - '0';
  if (byte >= 'A' && byte <= 'F') return byte - 'A' + 10;
  if (byte >= 'a' && byte <= 'f') return byte - 'a' + 10;
  return -1;
}

static protocol_config_t capture_config;

static protocol_bus_t parse_bus(const char **input, protocol_config_t *config) {
  const char *data = *input;
  if (strncmp(data, "I2C", 3) == 0 && (data[3] == '\0' || data[3] == ' ')) {
    *input = data + 3;
    return BUS_I2C;
  }
  int consumed = 0;
  if (strncmp(data, "UART ", 5) == 0) {
    unsigned int baud, bits, stops;
    char parity;
    if (sscanf(data + 5, "%6u %1u %c %1u%n", &baud, &bits, &parity, &stops, &consumed) != 4 ||
        baud < 1200 || baud > 999999 || bits < 5 || bits > 8 || stops < 1 || stops > 2 ||
        (parity != 'N' && parity != 'E' && parity != 'O'))
      return BUS_NONE;
    config->baud = baud;
    config->data_bits = (uint8_t)bits;
    config->stop_bits = (uint8_t)stops;
    config->parity = parity;
    *input = data + 5 + consumed;
    return BUS_UART;
  }
  if (strncmp(data, "SPI ", 4) == 0) {
    unsigned int cpol, cpha;
    char order;
    if (sscanf(data + 4, "%1u %1u %c%n", &cpol, &cpha, &order, &consumed) != 3 ||
        cpol > 1 || cpha > 1 || (order != 'M' && order != 'L'))
      return BUS_NONE;
    config->cpol = cpol != 0;
    config->cpha = cpha != 0;
    config->lsb_first = order == 'L';
    config->spi_word_bits = 8;
    data += 4 + consumed;
    if (strncmp(data, " W", 2) == 0) {
      unsigned int width;
      consumed = 0;
      if (sscanf(data + 2, "%2u%n", &width, &consumed) != 1 || width < 4 || width > 16)
        return BUS_NONE;
      config->spi_word_bits = (uint8_t)width;
      data += 2 + consumed;
    }
    *input = data;
    return BUS_SPI;
  }
  return BUS_NONE;
}

static const char *send_reply(const char *data, bool adjustable) {
  static char response[96];
  protocol_config_t config = {.clock_hz = 100000};
  unsigned int read_count = 0;
  if (adjustable) {
    unsigned int clock;
    int consumed = 0;
    if (sscanf(data, "%8u %2u %n", &clock, &read_count, &consumed) != 2 ||
        !consumed || clock < 10000 || clock > 10000000 || read_count > 16)
      return "ERR invalid clock or read length\n";
    config.clock_hz = clock;
    data += consumed;
  }
  protocol_bus_t bus = parse_bus(&data, &config);
  if (bus == BUS_NONE || *data != ' ') return "ERR invalid bus configuration\n";
  if ((adjustable && bus == BUS_UART) || (bus == BUS_SPI && read_count) ||
      (bus == BUS_I2C && config.clock_hz > 400000))
    return "ERR invalid clock or read length for bus\n";
  ++data;
  uint8_t payload[16];
  uint8_t received[16];
  uint16_t words[16];
  uint16_t received_words[16];
  uint8_t address = 0;
  unsigned int count = 0;
  bool address_pending = bus == BUS_I2C;
  while (*data) {
    unsigned int value = 0;
    unsigned int digits = 0;
    while (*data && *data != ' ') {
      int digit = hex_value(*data++);
      if (digit < 0 || ++digits > (bus == BUS_SPI ? 4u : 2u))
        return "ERR invalid hex value\n";
      value = (value << 4) | (unsigned int)digit;
    }
    if (!digits || (bus != BUS_SPI && digits != 2))
      return "ERR expected hex bytes\n";
    if (address_pending) {
      if (value < 0x08 || value > 0x77) return "ERR reserved I2C address\n";
      address = (uint8_t)value;
      address_pending = false;
    } else {
      if (count == sizeof(payload)) return "ERR send at most 16 values\n";
      if (bus == BUS_SPI) {
        if (value >= (1u << config.spi_word_bits)) return "ERR value exceeds SPI word size\n";
        words[count++] = (uint16_t)value;
      } else {
        payload[count++] = (uint8_t)value;
      }
    }
    if (*data && (*data++ != ' ' || !*data)) return "ERR expected hex bytes\n";
  }
  if (address_pending) return "ERR missing I2C address\n";
  if (!count && !read_count) return "ERR provide bytes to write or a read length\n";
  if (bus == BUS_SPI) read_count = count;
  int written = bus == BUS_SPI
      ? protocol_spi_transfer(&config, words, received_words, count)
      : protocol_send(bus, &config, address, payload, count, received, read_count);
  if (written == PICO_ERROR_RESOURCE_IN_USE) return "ERR stop capture before sending\n";
  if (written == PICO_ERROR_TIMEOUT) return "ERR I2C timeout\n";
  if (written < 0) return "ERR I2C transfer failed (NACK or bus error)\n";
  if (written != (int)count) return "ERR incomplete transfer\n";
  static const char hex[] = "0123456789ABCDEF";
  char *next = response + snprintf(response, sizeof(response), "OK %u", count);
  const int digits = bus == BUS_SPI ? (config.spi_word_bits + 3) / 4 : 2;
  for (unsigned int index = 0; index < read_count; ++index) {
    unsigned int value = bus == BUS_SPI ? received_words[index] : received[index];
    *next++ = ' ';
    for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4)
      *next++ = hex[(value >> shift) & 0xf];
  }
  *next++ = '\n';
  *next = '\0';
  return response;
}

// The firmware's minimal printf lacks long-long conversion. Emit ticks as decimal text.
static const char *format_tick(uint64_t tick, char text[21]) {
  char *digit = text + 20;
  *digit = '\0';
  do {
    *--digit = (char)('0' + tick % 10);
    tick /= 10;
  } while (tick != 0);
  return digit;
}

static const char *protocol_reply(void) {
  static char response[3500];
  protocol_bus_t bus = protocol_active();
  if (bus == BUS_NONE) return "ERR start protocol capture first\n";
  const char *name = bus == BUS_UART ? "UART" : bus == BUS_I2C ? "I2C" : "SPI";
  static protocol_record_t records[40];
  unsigned int dropped;
  bool more;
  size_t count = protocol_read(records, 40, &dropped, &more);
  size_t used = (size_t)snprintf(response, sizeof(response),
      "{\"mode\":\"protocol\",\"protocol\":\"%s\",\"tick_hz\":1000000,"
      "\"dropped\":%u,\"more\":%s,\"baud\":%" PRIu32 ",\"gpio\":17,\"word_bits\":%u,\"records\":[",
      name, dropped, more ? "true" : "false", capture_config.baud,
      bus == BUS_SPI ? (unsigned int)capture_config.spi_word_bits : 8u);
  for (size_t index = 0; index < count; ++index) {
    char tick_text[21];
    int n = snprintf(response + used, sizeof(response) - used,
        "%s{\"start_tick\":%s,\"value\":%d,\"status\":\"%s\"}",
        index ? "," : "", format_tick(records[index].tick, tick_text),
        (int)records[index].value, records[index].status);
    if (n < 0 || (size_t)n >= sizeof(response) - used - 3) return "ERR protocol response overflow\n";
    used += (size_t)n;
  }
  strcpy(response + used, "]}\n");
  return response;
}

static const char *scope_reply(const char *argument) {
  unsigned int rate;
  int consumed = 0;
  if (sscanf(argument, "%6u%n", &rate, &consumed) != 1 || argument[consumed] ||
      rate < SCOPE_MIN_RATE_HZ || rate > SCOPE_MAX_RATE_HZ)
    return "ERR invalid scope sample rate\n";
  if (protocol_active() != BUS_NONE)
    return "ERR stop protocol capture before using the scope\n";

  static uint16_t samples[SCOPE_SAMPLE_COUNT];
  static char reply[SCOPE_SAMPLE_COUNT * 5 + 128];
  const uint32_t actual_rate = scope_capture(rate, samples);
  if (!actual_rate)
    return "ERR ADC capture failed\n";

  size_t used = (size_t)snprintf(reply, sizeof(reply),
      "{\"mode\":\"scope\",\"sample_hz\":%" PRIu32 ",\"reference_mv\":3300,\"samples\":[", actual_rate);
  for (unsigned int index = 0; index < SCOPE_SAMPLE_COUNT; ++index) {
    used += (size_t)snprintf(reply + used, sizeof(reply) - used, "%s%u",
                            index ? "," : "", (unsigned int)samples[index]);
  }
  strcpy(reply + used, "]}\n");
  return reply;
}

static const char *get_response(void) {
  if (invalid_command) {
    return "ERR invalid command\n";
  }
  if (strcmp(command, "*IDN?") == 0) {
    return "ECE362,RP2350-DIGITAL-ANALYZER,PROTOCOL,0.2\n";
  }
  if (strcmp(command, "WAVEFORM?") == 0) {
    // Ticks are microseconds. Each edge is [tick, GPIO, new level].
    return "{\"mode\":\"waveform\",\"tick_hz\":1000000,"
           "\"initial\":{\"16\":0,\"17\":1},"
           "\"edges\":[[10,16,1],[20,17,0],[35,16,0]],\"end_tick\":50}\n";
  }
  if (strncmp(command, "SCOPE? ", 7) == 0) return scope_reply(command + 7);
  if (strcmp(command, "STOP") == 0) {
    protocol_stop();
    return "OK\n";
  }
  if (strncmp(command, "START ", 6) == 0) {
    const char *data = command + 6;
    protocol_config_t config = {0};
    protocol_bus_t bus = parse_bus(&data, &config);
    if (bus == BUS_NONE || *data) return "ERR invalid bus configuration\n";
    capture_config = config;
    protocol_start(bus, &capture_config);
    return protocol_reply();
  }
  if (strcmp(command, "PROTOCOL?") == 0) return protocol_reply();
  if (strncmp(command, "SEND ", 5) == 0) return send_reply(command + 5, false);
  if (strncmp(command, "TRANSFER ", 9) == 0) return send_reply(command + 9, true);
  return "ERR unknown command\n";
}

bool visa_init(void) {
  if (!stdio_usb_init()) {
    return false;
  }
  // Reserve this endpoint for command replies. Keep printf traffic off it.
  stdio_set_driver_enabled(&stdio_usb, false);
  return true;
}

void visa_poll(void) {
  protocol_service();
  if (!stdio_usb_connected()) {
    command_length = 0;
    invalid_command = false;
    return;
  }

  char input[64];
  int count = stdio_usb.in_chars(input, sizeof(input));
  for (int i = 0; i < count; ++i) {
    char byte = input[i];
    if (byte == '\n') {
      if (command_length > 0 && command[command_length - 1] == '\r') {
        --command_length;
      }
      if (command_length > 0 || invalid_command) {
        command[command_length] = '\0';
        const char *response = get_response();
        stdio_usb.out_chars(response, (int)strlen(response));
      }
      command_length = 0;
      invalid_command = false;
    } else if (command_length == sizeof(command) - 1 || byte == '\0') {
      invalid_command = true;
    } else if (!invalid_command) {
      command[command_length++] = byte;
    }
  }
}

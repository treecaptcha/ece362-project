/*
 * screen.c - ST7735 driver + measurement UI (Pico SDK, RP2350)
 *
 * Default wiring (from project doc, override with -D or edit below):
 *   SPI0 SCK=GP6, MOSI(TX)=GP7, CS=GP17, DC=GP18, RST=GP16, BL=GP19
 *
 * Build the standalone breadboard test with -DSCREEN_DEMO
 *   (target_compile_definitions(<tgt> PRIVATE SCREEN_DEMO))
 * CMake libs: pico_stdlib hardware_spi hardware_gpio
 */

#define SCREEN_DEMO

#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

/* ------------------------------------------------------------------ */
/* Config                                                             */
/* ------------------------------------------------------------------ */
#ifndef SCREEN_SPI
#define SCREEN_SPI spi0
#endif
#ifndef SCREEN_PIN_SCK
#define SCREEN_PIN_SCK 6
#endif
#ifndef SCREEN_PIN_MOSI
#define SCREEN_PIN_MOSI 7
#endif
#ifndef SCREEN_PIN_CS
#define SCREEN_PIN_CS 17
#endif
#ifndef SCREEN_PIN_DC
#define SCREEN_PIN_DC 18
#endif
#ifndef SCREEN_PIN_RST
#define SCREEN_PIN_RST 16
#endif
#ifndef SCREEN_PIN_BL
#define SCREEN_PIN_BL 19
#endif

#ifndef SCREEN_BAUD
#define SCREEN_BAUD (8 * 1000 * 1000) /* ST7735 tops out ~15 MHz; keep low for breadboard */
#endif

/* Landscape 160x128 (typical 1.8" module). */
#ifndef SCREEN_W
#define SCREEN_W 160
#endif
#ifndef SCREEN_H
#define SCREEN_H 128
#endif

/* Panel RAM offsets. 1.8" green-tab usually needs X=2,Y=1; red/black tab 0,0.
 * 0.96" 80x160 modules typically need 1,26 (swap W/H and MADCTL too). */
#ifndef SCREEN_X_OFFSET
#define SCREEN_X_OFFSET 0
#endif
#ifndef SCREEN_Y_OFFSET
#define SCREEN_Y_OFFSET 0
#endif

/* MADCTL: MY=0x80 MX=0x40 MV=0x20 BGR=0x08.
 * 0xA0 = landscape. If colors look swapped (red<->blue) add/remove 0x08.
 * If image is mirrored try 0x60, 0x68 or 0xA8. */
#ifndef SCREEN_MADCTL
#define SCREEN_MADCTL 0xA0
#endif

/* ------------------------------------------------------------------ */
/* Colors (RGB565)                                                    */
/* ------------------------------------------------------------------ */
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define COL_BLACK RGB565(0, 0, 0)
#define COL_WHITE RGB565(255, 255, 255)
#define COL_GREY  RGB565(120, 120, 120)
#define COL_RED   RGB565(255, 60, 60)

/* ------------------------------------------------------------------ */
/* ST7735 commands                                                    */
/* ------------------------------------------------------------------ */
#define ST_SWRESET 0x01
#define ST_SLPOUT  0x11
#define ST_NORON   0x13
#define ST_INVOFF  0x20
#define ST_DISPON  0x29
#define ST_CASET   0x2A
#define ST_RASET   0x2B
#define ST_RAMWR   0x2C
#define ST_MADCTL  0x36
#define ST_COLMOD  0x3A
#define ST_FRMCTR1 0xB1
#define ST_FRMCTR2 0xB2
#define ST_FRMCTR3 0xB3
#define ST_INVCTR  0xB4
#define ST_PWCTR1  0xC0
#define ST_PWCTR2  0xC1
#define ST_PWCTR3  0xC2
#define ST_PWCTR4  0xC3
#define ST_PWCTR5  0xC4
#define ST_VMCTR1  0xC5
#define ST_GMCTRP1 0xE0
#define ST_GMCTRN1 0xE1

/* Special glyph codes (not in ASCII) */
#define GLYPH_MU  ((char)0x80)
#define GLYPH_OHM ((char)0x81)

/* ------------------------------------------------------------------ */
/* 5x7 font, ASCII 32..122, column-major, bit0 = top row              */
/* ------------------------------------------------------------------ */
static const uint8_t font5x7[91][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* space */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* ! */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* " */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* # */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* $ */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* % */
    {0x36, 0x49, 0x56, 0x20, 0x50}, /* & */
    {0x00, 0x08, 0x07, 0x03, 0x00}, /* ' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* ( */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ) */
    {0x2A, 0x1C, 0x7F, 0x1C, 0x2A}, /* * */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* + */
    {0x00, 0x80, 0x70, 0x30, 0x00}, /* , */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* - */
    {0x00, 0x00, 0x60, 0x60, 0x00}, /* . */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* / */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* 0 */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* 1 */
    {0x72, 0x49, 0x49, 0x49, 0x46}, /* 2 */
    {0x21, 0x41, 0x49, 0x4D, 0x33}, /* 3 */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* 4 */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* 5 */
    {0x3C, 0x4A, 0x49, 0x49, 0x31}, /* 6 */
    {0x41, 0x21, 0x11, 0x09, 0x07}, /* 7 */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* 8 */
    {0x46, 0x49, 0x49, 0x29, 0x1E}, /* 9 */
    {0x00, 0x00, 0x14, 0x00, 0x00}, /* : */
    {0x00, 0x40, 0x34, 0x00, 0x00}, /* ; */
    {0x00, 0x08, 0x14, 0x22, 0x41}, /* < */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* = */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* > */
    {0x02, 0x01, 0x59, 0x09, 0x06}, /* ? */
    {0x3E, 0x41, 0x5D, 0x59, 0x4E}, /* @ */
    {0x7C, 0x12, 0x11, 0x12, 0x7C}, /* A */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* B */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* C */
    {0x7F, 0x41, 0x41, 0x41, 0x3E}, /* D */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* E */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* F */
    {0x3E, 0x41, 0x41, 0x51, 0x73}, /* G */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* H */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* I */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* J */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* K */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* L */
    {0x7F, 0x02, 0x1C, 0x02, 0x7F}, /* M */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* N */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* O */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* P */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* Q */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* R */
    {0x26, 0x49, 0x49, 0x49, 0x32}, /* S */
    {0x03, 0x01, 0x7F, 0x01, 0x03}, /* T */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* U */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* V */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* W */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* X */
    {0x03, 0x04, 0x78, 0x04, 0x03}, /* Y */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* Z */
    {0x00, 0x00, 0x7F, 0x41, 0x41}, /* [ */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* \ */
    {0x41, 0x41, 0x7F, 0x00, 0x00}, /* ] */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* ^ */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* _ */
    {0x00, 0x03, 0x07, 0x08, 0x00}, /* ` */
    {0x20, 0x54, 0x54, 0x78, 0x40}, /* a */
    {0x7F, 0x28, 0x44, 0x44, 0x38}, /* b */
    {0x38, 0x44, 0x44, 0x44, 0x28}, /* c */
    {0x38, 0x44, 0x44, 0x28, 0x7F}, /* d */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* e */
    {0x00, 0x08, 0x7E, 0x09, 0x02}, /* f */
    {0x18, 0xA4, 0xA4, 0x9C, 0x78}, /* g */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* h */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* i */
    {0x20, 0x40, 0x40, 0x3D, 0x00}, /* j */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* k */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* l */
    {0x7C, 0x04, 0x78, 0x04, 0x78}, /* m */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* n */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* o */
    {0xFC, 0x18, 0x24, 0x24, 0x18}, /* p */
    {0x18, 0x24, 0x24, 0x18, 0xFC}, /* q */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* r */
    {0x48, 0x54, 0x54, 0x54, 0x24}, /* s */
    {0x04, 0x04, 0x3F, 0x44, 0x24}, /* t */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* u */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* v */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* w */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* x */
    {0x4C, 0x90, 0x90, 0x90, 0x7C}, /* y */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* z */
};
static const uint8_t glyph_mu[5]  = {0xFC, 0x40, 0x40, 0x20, 0x7C};
static const uint8_t glyph_ohm[5] = {0x4E, 0x71, 0x01, 0x71, 0x4E};

static const uint8_t *glyph_for(char c) {
    static const uint8_t blank[5] = {0, 0, 0, 0, 0};
    if (c == GLYPH_MU)  return glyph_mu;
    if (c == GLYPH_OHM) return glyph_ohm;
    if (c >= 32 && c <= 122) return font5x7[c - 32];
    return blank;
}

/* ------------------------------------------------------------------ */
/* Low-level SPI                                                      */
/* ------------------------------------------------------------------ */
static inline void cs_low(void)  { gpio_put(SCREEN_PIN_CS, 0); }
static inline void cs_high(void) { gpio_put(SCREEN_PIN_CS, 1); }

static void lcd_cmd(uint8_t cmd) {
    gpio_put(SCREEN_PIN_DC, 0);
    cs_low();
    spi_write_blocking(SCREEN_SPI, &cmd, 1);
    cs_high();
}

static void lcd_data(const uint8_t *data, size_t len) {
    gpio_put(SCREEN_PIN_DC, 1);
    cs_low();
    spi_write_blocking(SCREEN_SPI, data, len);
    cs_high();
}

static void lcd_cmd_args(uint8_t cmd, const uint8_t *args, size_t n) {
    lcd_cmd(cmd);
    if (n) lcd_data(args, n);
}

static void set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    x0 += SCREEN_X_OFFSET; x1 += SCREEN_X_OFFSET;
    y0 += SCREEN_Y_OFFSET; y1 += SCREEN_Y_OFFSET;
    uint8_t ca[4] = {x0 >> 8, x0 & 0xFF, x1 >> 8, x1 & 0xFF};
    uint8_t ra[4] = {y0 >> 8, y0 & 0xFF, y1 >> 8, y1 & 0xFF};
    lcd_cmd_args(ST_CASET, ca, 4);
    lcd_cmd_args(ST_RASET, ra, 4);
    lcd_cmd(ST_RAMWR);
}

/* Pixel buffer holds big-endian RGB565 ready to send. */
static inline uint16_t be565(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }

static void fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0) return;

    uint16_t buf[64];
    uint16_t c = be565(color);
    for (int i = 0; i < 64; i++) buf[i] = c;

    set_window(x, y, x + w - 1, y + h - 1);
    gpio_put(SCREEN_PIN_DC, 1);
    cs_low();
    uint32_t total = (uint32_t)w * h;
    while (total) {
        uint32_t n = total > 64 ? 64 : total;
        spi_write_blocking(SCREEN_SPI, (const uint8_t *)buf, n * 2);
        total -= n;
    }
    cs_high();
}

/* ------------------------------------------------------------------ */
/* Text                                                               */
/* ------------------------------------------------------------------ */
#define MAX_SCALE 6
#define CHAR_W(s) (6 * (s)) /* 5 px glyph + 1 px spacing */
#define CHAR_H(s) (8 * (s))

static uint16_t char_buf[CHAR_W(MAX_SCALE) * CHAR_H(MAX_SCALE)];

static void draw_char(int x, int y, char c, int scale, uint16_t fg, uint16_t bg) {
    if (scale < 1) scale = 1;
    if (scale > MAX_SCALE) scale = MAX_SCALE;
    if (x < 0 || y < 0 || x + CHAR_W(scale) > SCREEN_W || y + CHAR_H(scale) > SCREEN_H) return;

    const uint8_t *g = glyph_for(c);
    uint16_t f = be565(fg), b = be565(bg);
    int w = CHAR_W(scale), h = CHAR_H(scale);

    for (int py = 0; py < h; py++) {
        int row = py / scale;
        for (int px = 0; px < w; px++) {
            int col = px / scale;
            bool on = (col < 5) && ((g[col] >> row) & 1);
            char_buf[py * w + px] = on ? f : b;
        }
    }
    set_window(x, y, x + w - 1, y + h - 1);
    lcd_data((const uint8_t *)char_buf, (size_t)w * h * 2);
}

static void draw_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg) {
    for (; *s; s++, x += CHAR_W(scale)) draw_char(x, y, *s, scale, fg, bg);
}

/* Draw s centered inside a fixed field of `field` chars (space padded both
 * sides) so it overwrites old content without clearing -> no flicker. */
static void draw_text_field(int x, int y, const char *s, int field, int scale,
                            uint16_t fg, uint16_t bg) {
    char buf[16];
    int len = (int)strlen(s);
    if (field > 15) field = 15;
    if (len > field) len = field;
    int left = (field - len) / 2;
    memset(buf, ' ', field);
    memcpy(buf + left, s, len);
    buf[field] = '\0';
    draw_text(x, y, buf, scale, fg, bg);
}

static int text_width(const char *s, int scale) {
    int n = (int)strlen(s);
    return n ? n * CHAR_W(scale) - scale : 0;
}

/* ------------------------------------------------------------------ */
/* UI layout                                                          */
/* ------------------------------------------------------------------ */
#define HEADER_H      20
#define VALUE_SCALE   4
#define VALUE_FIELD   6                          /* "-100.0" is the widest */
#define VALUE_X       ((SCREEN_W - VALUE_FIELD * CHAR_W(VALUE_SCALE)) / 2)
#define VALUE_Y       44
#define UNIT_SCALE    4
#define UNIT_FIELD    3
#define UNIT_X        ((SCREEN_W - UNIT_FIELD * CHAR_W(UNIT_SCALE)) / 2)
#define UNIT_Y        92

static screen_mode_t cur_mode = SCREEN_MODE_OFF;

typedef struct {
    const char *title;
    char base_unit;     /* 0 = none */
    uint16_t color;
    bool measures;
} mode_info_t;

static const mode_info_t mode_info[] = {
    [SCREEN_MODE_OFF]       = {"OFF",         0,         COL_GREY,              false},
    [SCREEN_MODE_VOLTMETER] = {"VOLTMETER",   'V',       RGB565(255, 200, 0),   true},
    [SCREEN_MODE_AMMETER]   = {"AMMETER",     'A',       RGB565(0, 220, 120),   true},
    [SCREEN_MODE_RESISTOR]  = {"RESISTANCE",  GLYPH_OHM, RGB565(80, 160, 255),  true},
    [SCREEN_MODE_CAPACITOR] = {"CAPACITANCE", 'F',       RGB565(220, 100, 255), true},
    [SCREEN_MODE_UNKNOWN]   = {"UNKNOWN",     0,         COL_GREY,              false},
    [SCREEN_MODE_VISA]      = {"USB VISA",    0,         RGB565(0, 200, 220),   false},
    [SCREEN_MODE_AD2]       = {"USB AD2",     0,         RGB565(255, 130, 60),  false},
};

/* ------------------------------------------------------------------ */
/* Auto-ranging                                                       */
/* ------------------------------------------------------------------ */
typedef struct { double scale; char sym; } prefix_t;
static const prefix_t prefixes[] = {
    {1e-12, 'p'}, {1e-9, 'n'}, {1e-6, GLYPH_MU}, {1e-3, 'm'},
    {1.0, 0},     {1e3, 'k'},  {1e6, 'M'},
};
#define N_PREFIX   ((int)(sizeof(prefixes) / sizeof(prefixes[0])))
#define PREFIX_ONE 4

/* Formats base_value into num_out (e.g. "22.12", "-1.010") and unit_out
 * (e.g. "mV"). 4 significant digits. */
static void format_value(double v, char base_unit, char *num_out, size_t num_sz,
                         char *unit_out, size_t unit_sz) {
    double a = fabs(v);
    int idx = PREFIX_ONE;
    if (a < 1e-12) a = 0.0;

    double scaled = a / prefixes[idx].scale;
    if (a > 0.0) {
        while (scaled >= 1000.0 && idx < N_PREFIX - 1) { idx++; scaled = a / prefixes[idx].scale; }
        while (scaled < 1.0 && idx > 0)               { idx--; scaled = a / prefixes[idx].scale; }
    }

    int dec;
    for (;;) {
        dec = (scaled < 10.0) ? 3 : (scaled < 100.0) ? 2 : 1;
        double p = pow(10.0, dec);
        double r = round(scaled * p) / p;
        if (r >= 1000.0 && idx < N_PREFIX - 1) { /* e.g. 999.96 -> 1.000 of next prefix */
            idx++;
            scaled = a / prefixes[idx].scale;
            continue;
        }
        break;
    }

    bool neg = (v < 0.0) && (a > 0.0);
    snprintf(num_out, num_sz, "%s%.*f", neg ? "-" : "", dec, scaled);

    size_t n = 0;
    if (prefixes[idx].sym && n + 1 < unit_sz) unit_out[n++] = prefixes[idx].sym;
    if (base_unit && n + 1 < unit_sz)         unit_out[n++] = base_unit;
    unit_out[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */
static void st7735_init_sequence(void) {
    gpio_put(SCREEN_PIN_RST, 1); sleep_ms(10);
    gpio_put(SCREEN_PIN_RST, 0); sleep_ms(20);
    gpio_put(SCREEN_PIN_RST, 1); sleep_ms(150);

    lcd_cmd(ST_SWRESET); sleep_ms(150);
    lcd_cmd(ST_SLPOUT);  sleep_ms(500);

    { const uint8_t a[] = {0x01, 0x2C, 0x2D};                         lcd_cmd_args(ST_FRMCTR1, a, sizeof a); }
    { const uint8_t a[] = {0x01, 0x2C, 0x2D};                         lcd_cmd_args(ST_FRMCTR2, a, sizeof a); }
    { const uint8_t a[] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};       lcd_cmd_args(ST_FRMCTR3, a, sizeof a); }
    { const uint8_t a[] = {0x07};                                     lcd_cmd_args(ST_INVCTR,  a, sizeof a); }
    { const uint8_t a[] = {0xA2, 0x02, 0x84};                         lcd_cmd_args(ST_PWCTR1,  a, sizeof a); }
    { const uint8_t a[] = {0xC5};                                     lcd_cmd_args(ST_PWCTR2,  a, sizeof a); }
    { const uint8_t a[] = {0x0A, 0x00};                               lcd_cmd_args(ST_PWCTR3,  a, sizeof a); }
    { const uint8_t a[] = {0x8A, 0x2A};                               lcd_cmd_args(ST_PWCTR4,  a, sizeof a); }
    { const uint8_t a[] = {0x8A, 0xEE};                               lcd_cmd_args(ST_PWCTR5,  a, sizeof a); }
    { const uint8_t a[] = {0x0E};                                     lcd_cmd_args(ST_VMCTR1,  a, sizeof a); }
    lcd_cmd(ST_INVOFF);
    { const uint8_t a[] = {SCREEN_MADCTL};                            lcd_cmd_args(ST_MADCTL,  a, sizeof a); }
    { const uint8_t a[] = {0x05};                                     lcd_cmd_args(ST_COLMOD,  a, sizeof a); } /* 16-bit */

    { const uint8_t a[] = {0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D,
                           0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10};
      lcd_cmd_args(ST_GMCTRP1, a, sizeof a); }
    { const uint8_t a[] = {0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D,
                           0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10};
      lcd_cmd_args(ST_GMCTRN1, a, sizeof a); }

    lcd_cmd(ST_NORON);  sleep_ms(10);
    lcd_cmd(ST_DISPON); sleep_ms(100);
}

void screen_init(void) {
    spi_init(SCREEN_SPI, SCREEN_BAUD);
    spi_set_format(SCREEN_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(SCREEN_PIN_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(SCREEN_PIN_MOSI, GPIO_FUNC_SPI);

    const uint outs[] = {SCREEN_PIN_CS, SCREEN_PIN_DC, SCREEN_PIN_RST, SCREEN_PIN_BL};
    for (size_t i = 0; i < sizeof outs / sizeof outs[0]; i++) {
        gpio_init(outs[i]);
        gpio_set_dir(outs[i], GPIO_OUT);
    }
    cs_high();
    gpio_put(SCREEN_PIN_BL, 0);

    st7735_init_sequence();
    fill_rect(0, 0, SCREEN_W, SCREEN_H, COL_BLACK);
    gpio_put(SCREEN_PIN_BL, 1);
    cur_mode = SCREEN_MODE_OFF;
    screen_set_mode(SCREEN_MODE_OFF);
}

void screen_set_backlight(bool on) {
    gpio_put(SCREEN_PIN_BL, on ? 1 : 0);
}

screen_mode_t screen_mode_from_knob(uint8_t knob_pos) {
    return (knob_pos <= 7) ? (screen_mode_t)knob_pos : SCREEN_MODE_UNKNOWN;
}

void screen_set_mode(screen_mode_t mode) {
    if ((int)mode < 0 || (int)mode > SCREEN_MODE_AD2) mode = SCREEN_MODE_UNKNOWN;
    cur_mode = mode;
    const mode_info_t *mi = &mode_info[mode];

    fill_rect(0, 0, SCREEN_W, SCREEN_H, COL_BLACK);

    if (mode == SCREEN_MODE_OFF) {
        screen_set_backlight(false);
        return;
    }
    screen_set_backlight(true);

    /* Header bar with mode title */
    fill_rect(0, 0, SCREEN_W, HEADER_H, mi->color);
    int tw = text_width(mi->title, 2);
    draw_text((SCREEN_W - tw) / 2, 2, mi->title, 2, COL_BLACK, mi->color);

    if (mi->measures) {
        /* placeholder until first reading */
        draw_text_field(VALUE_X, VALUE_Y, "----", VALUE_FIELD, VALUE_SCALE, COL_WHITE, COL_BLACK);
        char u[2] = {mi->base_unit, '\0'};
        draw_text_field(UNIT_X, UNIT_Y, u, UNIT_FIELD, UNIT_SCALE, mi->color, COL_BLACK);
    } else if (mode == SCREEN_MODE_VISA || mode == SCREEN_MODE_AD2) {
        const char *big = (mode == SCREEN_MODE_VISA) ? "VISA" : "AD2";
        int bw = text_width(big, 5);
        draw_text((SCREEN_W - bw) / 2, 50, big, 5, mi->color, COL_BLACK);
        const char *sub = "USB connected";
        draw_text((SCREEN_W - text_width(sub, 1)) / 2, 100, sub, 1, COL_GREY, COL_BLACK);
    } else { /* UNKNOWN */
        const char *q = "?";
        draw_text((SCREEN_W - text_width(q, 6)) / 2, 50, q, 6, COL_GREY, COL_BLACK);
    }
}

void screen_show_value(double base_value) {
    const mode_info_t *mi = &mode_info[cur_mode];
    if (!mi->measures) return;

    if (isnan(base_value)) {
        draw_text_field(VALUE_X, VALUE_Y, "----", VALUE_FIELD, VALUE_SCALE, COL_WHITE, COL_BLACK);
        return;
    }

    char num[24], unit[4];
    format_value(base_value, mi->base_unit, num, sizeof num, unit, sizeof unit);
    draw_text_field(VALUE_X, VALUE_Y, num,  VALUE_FIELD, VALUE_SCALE, COL_WHITE, COL_BLACK);
    draw_text_field(UNIT_X,  UNIT_Y,  unit, UNIT_FIELD,  UNIT_SCALE,  mi->color, COL_BLACK);
}

void screen_show_overload(void) {
    const mode_info_t *mi = &mode_info[cur_mode];
    if (!mi->measures) return;
    char u[2] = {mi->base_unit, '\0'};
    draw_text_field(VALUE_X, VALUE_Y, "OL", VALUE_FIELD, VALUE_SCALE, COL_RED, COL_BLACK);
    draw_text_field(UNIT_X,  UNIT_Y,  u,    UNIT_FIELD,  UNIT_SCALE,  mi->color, COL_BLACK);
}

/* ------------------------------------------------------------------ */
/* Breadboard demo: cycles every mode and sweeps through unit ranges  */
/* ------------------------------------------------------------------ */
#ifdef SCREEN_DEMO
int main(void) {
    stdio_init_all();
    screen_init();

    static const struct { screen_mode_t m; double v[6]; } demo[] = {
        {SCREEN_MODE_VOLTMETER, {3.30, 0.02212, 900e-6, -1.234, 12.5, 0.0}},
        {SCREEN_MODE_AMMETER,   {0.015, 1.5, 250e-6, 0.99996, 0.0, 0.0}},
        {SCREEN_MODE_RESISTOR,  {1010.0, 11e6, 4.7, 100e3, 999.96, 0.0}},
        {SCREEN_MODE_CAPACITOR, {22e-6, 50e-9, 100e-12, 1e-3, 4.7e-6, 0.0}},
    };

    while (true) {
        for (size_t i = 0; i < sizeof demo / sizeof demo[0]; i++) {
            screen_set_mode(demo[i].m);
            for (int j = 0; j < 6; j++) {
                screen_show_value(demo[i].v[j]);
                sleep_ms(900);
            }
            screen_show_overload();
            sleep_ms(900);
        }
        screen_set_mode(SCREEN_MODE_VISA); sleep_ms(1500);
        screen_set_mode(SCREEN_MODE_AD2);  sleep_ms(1500);
        screen_set_mode(SCREEN_MODE_UNKNOWN); sleep_ms(1500);
        screen_set_mode(SCREEN_MODE_OFF);  sleep_ms(1500);
    }
}
#endif
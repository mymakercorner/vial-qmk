/* Copyright 2026 Eric Becourt (Rico https://mymakercorner.com)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/* Leyden Jar V2 test of the TFT display (J7) and the rotary encoder (J9).
 *
 * Status screen on the ST7789 (240x240):
 *   - colour bars R, G, B, W: checks the colour order and the inversion setting;
 *   - active layer, Num/Caps/Scroll lock states from the host;
 *   - encoder: step count (+1 per clockwise step) and last direction;
 *   - encoder button: state and number of presses (as seen by the keymap, debounced);
 *   - capacitive matrix: enabled flag and DAC threshold of bin 0 (1023 = no matrix);
 *   - uptime, refreshed every second (shows the display and the SPI keep running), and the
 *     backlight level (QMK backlight feature, PWM on GP36: BL_* keycodes or Vial's slider).
 *
 * The keymaps are JSON (no keymap.c), and the Leyden Jar code (ps2_glue.c) already uses
 * the _kb hooks, so this file uses the _user ones.
 */

#include QMK_KEYBOARD_H
#include <stdio.h>
#include "qp.h"
#include "print.h"
#include "common.h"
#include "graphics/robotomono20.qff.h"
#include "graphics/thintel15.qff.h"

/* Colours as hue, saturation, value (Quantum Painter's colour arguments). */
#define C_BLACK 0, 0, 0
#define C_WHITE 0, 0, 255
#define C_RED   0, 255, 255
#define C_GREEN 85, 255, 255
#define C_BLUE  170, 255, 255

#define MARGIN_X        8
#define REFRESH_MS      50

static painter_device_t      lcd;
static painter_font_handle_t font_big;
static painter_font_handle_t font_small;
static bool                  lcd_ok;

/* Values shown on the screen, and the copy last drawn (redraw only what changed). */
typedef struct {
    uint8_t  layer;
    led_t    leds;
    int32_t  enc_count;
    int8_t   enc_last_dir; /* +1 clockwise, -1 counter-clockwise, 0 none yet */
    bool     btn_down;
    uint32_t btn_presses;
    bool     matrix_enabled;
    uint16_t dac_threshold;
    uint32_t uptime_s;
    uint8_t  bl_level; /* 0 when the backlight is off */
} screen_state_t;

static screen_state_t now;
static screen_state_t drawn;
static bool           full_redraw = true;

/* Screen rows (y), set from the font heights in draw_static(). */
static uint16_t y_layer, y_enc, y_btn, y_locks, y_matrix, y_uptime;

/*===========================================================================*/
/* Drawing.                                                                  */
/*===========================================================================*/

static void text(uint16_t x, uint16_t y, painter_font_handle_t font, const char *s, uint8_t h, uint8_t sat, uint8_t v) {
    qp_drawtext_recolor(lcd, x, y, font, s, h, sat, v, C_BLACK);
}

static void text_white(uint16_t x, uint16_t y, painter_font_handle_t font, const char *s) {
    text(x, y, font, s, C_WHITE);
}

static void lock_box(uint16_t x, const char *name, bool on) {
    const uint16_t w = 70, h = font_small->line_height + 6;

    if (on) {
        qp_rect(lcd, x, y_locks, x + w - 1, y_locks + h - 1, C_GREEN, true);
        qp_drawtext_recolor(lcd, x + (w - qp_textwidth(font_small, name)) / 2, y_locks + 3, font_small, name, C_BLACK, C_GREEN);
    } else {
        qp_rect(lcd, x, y_locks, x + w - 1, y_locks + h - 1, C_BLACK, true);
        qp_rect(lcd, x, y_locks, x + w - 1, y_locks + h - 1, 0, 0, 96, false);
        qp_drawtext_recolor(lcd, x + (w - qp_textwidth(font_small, name)) / 2, y_locks + 3, font_small, name, 0, 0, 96, C_BLACK);
    }
}

static void draw_static(void) {
    const uint16_t big = font_big->line_height, small = font_small->line_height;
    uint16_t       y   = 4;
    const char    *title = "Leyden Jar V2";
    const char    *sub   = "QMK display + encoder test";

    qp_rect(lcd, 0, 0, LCD_WIDTH - 1, LCD_HEIGHT - 1, C_BLACK, true);

    text(((int)LCD_WIDTH - qp_textwidth(font_big, title)) / 2, y, font_big, title, C_WHITE);
    y += big;
    text(((int)LCD_WIDTH - qp_textwidth(font_small, sub)) / 2, y, font_small, sub, 0, 0, 160);
    y += small + 4;

    /* Colour bars: if red shows as cyan (etc.) the panel needs the other inversion
       setting; if red and blue are swapped it wants BGR order. */
    static const struct {
        uint8_t     h, s, v;
        const char *name;
    } bars[] = {{C_RED, "R"}, {C_GREEN, "G"}, {C_BLUE, "B"}, {C_WHITE, "W"}};
    const uint16_t bw = LCD_WIDTH / 4, bh = small + 8;
    for (uint8_t i = 0; i < 4; i++) {
        qp_rect(lcd, i * bw, y, i * bw + bw - 1, y + bh - 1, bars[i].h, bars[i].s, bars[i].v, true);
        qp_drawtext_recolor(lcd, i * bw + (bw - qp_textwidth(font_small, bars[i].name)) / 2, y + 4, font_small, bars[i].name, C_BLACK, bars[i].h, bars[i].s, bars[i].v);
    }
    y += bh + 6;

    y_layer = y;
    y += big + 2;
    y_enc = y;
    y += big + 2;
    y_btn = y;
    y += big + 6;
    y_locks = y;
    y += small + 6 + 8;
    y_matrix = y;
    y += small + 4;
    y_uptime = y;

    text(MARGIN_X, y_layer, font_big, "Layer", 0, 0, 160);
    text(MARGIN_X, y_enc, font_big, "Enc", 0, 0, 160);
    text(MARGIN_X, y_btn, font_big, "Button", 0, 0, 160);
}

static void draw_dynamic(void) {
    char           buf[40];
    const uint16_t x_val = MARGIN_X + qp_textwidth(font_big, "Button  ");

    if (full_redraw || now.layer != drawn.layer) {
        snprintf(buf, sizeof(buf), "%-6u", now.layer);
        text_white(x_val, y_layer, font_big, buf);
    }

    if (full_redraw || now.enc_count != drawn.enc_count || now.enc_last_dir != drawn.enc_last_dir) {
        snprintf(buf, sizeof(buf), "%+-5ld", (long)now.enc_count);
        text_white(x_val, y_enc, font_big, buf);
        const char *dir = now.enc_last_dir > 0 ? " CW" : (now.enc_last_dir < 0 ? "CCW" : "  -");
        text(x_val + qp_textwidth(font_big, "00000 "), y_enc, font_big, dir, now.enc_last_dir > 0 ? 128 : 30, now.enc_last_dir ? 255 : 0, 255);
    }

    if (full_redraw || now.btn_down != drawn.btn_down || now.btn_presses != drawn.btn_presses) {
        if (now.btn_down) {
            text(x_val, y_btn, font_big, "DOWN", C_GREEN);
        } else {
            text_white(x_val, y_btn, font_big, "up  ");
        }
        snprintf(buf, sizeof(buf), "x%-4lu", (unsigned long)now.btn_presses);
        text_white(x_val + qp_textwidth(font_big, "00000 "), y_btn, font_big, buf);
    }

    if (full_redraw || now.leds.raw != drawn.leds.raw) {
        lock_box(MARGIN_X, "NUM", now.leds.num_lock);
        lock_box(MARGIN_X + 76, "CAPS", now.leds.caps_lock);
        lock_box(MARGIN_X + 152, "SCROLL", now.leds.scroll_lock);
    }

    if (full_redraw || now.matrix_enabled != drawn.matrix_enabled || now.dac_threshold != drawn.dac_threshold) {
        snprintf(buf, sizeof(buf), "Matrix %-8s DAC threshold %-5u", now.matrix_enabled ? "enabled" : "DISABLED", now.dac_threshold);
        text(MARGIN_X, y_matrix, font_small, buf, 0, 0, 200);
    }

    if (full_redraw || now.uptime_s != drawn.uptime_s || now.bl_level != drawn.bl_level) {
        snprintf(buf, sizeof(buf), "Up %-6lu s  SPI %u MHz  BL %2u/%u ", (unsigned long)now.uptime_s, (unsigned)(150U / LCD_SPI_DIVISOR), now.bl_level, (unsigned)BACKLIGHT_LEVELS);
        text(MARGIN_X, y_uptime, font_small, buf, 0, 0, 200);
    }

    qp_flush(lcd);
    drawn       = now;
    full_redraw = false;
}

/*===========================================================================*/
/* QMK hooks.                                                                */
/*===========================================================================*/

void keyboard_post_init_user(void) {
    font_big   = qp_load_font_mem(font_robotomono20);
    font_small = qp_load_font_mem(font_thintel15);

    lcd    = qp_st7789_make_spi_device(LCD_WIDTH, LCD_HEIGHT, LCD_CS_PIN, LCD_DC_PIN, LCD_RST_PIN, LCD_SPI_DIVISOR, LCD_SPI_MODE);
    lcd_ok = lcd != NULL && font_big != NULL && font_small != NULL && qp_init(lcd, LCD_ROTATION);
    if (!lcd_ok) {
        uprintf("TFT: init FAILED (device %p, fonts %p %p)\n", lcd, font_big, font_small);
        return;
    }
    qp_power(lcd, true);
    draw_static();
    full_redraw = true;
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    if (IS_ENCODEREVENT(record->event)) {
        if (record->event.pressed) {
            const bool cw = record->event.type == ENCODER_CW_EVENT;
            now.enc_count += cw ? 1 : -1;
            now.enc_last_dir = cw ? 1 : -1;
        }
    } else if (IS_KEYEVENT(record->event) && record->event.key.row == LEYDEN_JAR_EXTRA_KEY_ROW && record->event.key.col == LEYDEN_JAR_EXTRA_KEY_COL) {
        now.btn_down = record->event.pressed;
        if (record->event.pressed) {
            now.btn_presses++;
        }
    }
    return true;
}

void housekeeping_task_user(void) {
    static uint32_t last_refresh;

    if (!lcd_ok || timer_elapsed32(last_refresh) < REFRESH_MS) {
        return;
    }
    last_refresh = timer_read32();

    now.layer          = get_highest_layer(layer_state | default_layer_state);
    now.leds           = host_keyboard_led_state();
    now.matrix_enabled = leyden_jar_is_enabled();
    leyden_jar_get_dac_threshold(&now.dac_threshold, 0);
    now.uptime_s = timer_read32() / 1000U;
    now.bl_level = is_backlight_enabled() ? get_backlight_level() : 0;

    draw_dynamic(); /* draws only the fields that changed */
}

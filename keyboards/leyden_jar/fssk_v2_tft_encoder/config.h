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

#pragma once

/* Hypothetical keyboard: the FSSK V2 target (Model F Labs FSSK Round 2 on the Leyden Jar V2
   controller, RP2350B QFN-80) plus the two V2 user-interface extras, to test them in QMK:
   - an ST7789 240x240 SPI TFT on J7 pins 11-18 (Quantum Painter), see fssk_v2_tft_encoder.c;
   - a KY-040 style rotary encoder with push button on J9 (QMK encoder map, remappable in Vial).
   Everything else is fssk_v2 as it is. Compared with the Rev 3 targets:
   - no PCA9557 IO expander: the J2 LEDs and the PS/2 daughterboard presence pin are
     plain GPIOs (see the LEYDEN_JAR_V2 part of io_expander.c);
   - 8 MB flash (RP_FLASH_SIZE in mcuconf.h), wear-leveling EEPROM at the top of it;
   - the core runs from an external 1.1 V LDO; the on-chip regulator is left as the
     bootrom configured it (no overclocking, nothing to program). */
#define LEYDEN_JAR_V2
#define LEYDEN_JAR_LED0_PIN       GP44
#define LEYDEN_JAR_LED1_PIN       GP43
#define LEYDEN_JAR_LED2_PIN       GP42
#define LEYDEN_JAR_PS2_DETECT_PIN GP40

/* RP2350 I2C device 0 is used by QMK API.
 * It drives the DAC chip that gives the voltage threshold value for the capsense management.
*/
#define I2C_DRIVER I2CD0
#define I2C1_SDA_PIN GP16
#define I2C1_SCL_PIN GP17
#define I2C1_CLOCK_SPEED 400000

#define HAPTIC_ENABLE_PIN GP28
#define SOLENOID_PIN GP29
#define SOLENOID_DEFAULT_DWELL 20
#define SOLENOID_MIN_DWELL 4
#define SOLENOID_MAX_DWELL 100

/* PS/2 keyboard-device output on the J4 Ext port (PS/2 AT daughterboard), same pins
   and boot-time haptic/PS/2 latch as the Rev 3 F77, see keyboards/leyden_jar/f77/config.h. */
#define PS2_DEVICE_ENABLE
#define PS2_CLOCK_PIN GP28
#define PS2_DATA_PIN GP29
#define PS2_TRACE_ENABLED 0

/* Emulated EEPROM size is increased from 4KiB (the default) to 16KiB.
   We can also define and store in EEPROM up to 64 different VIAL macros.
 */
#define WEAR_LEVELING_BACKING_SIZE  32768
#define DYNAMIC_KEYMAP_MACRO_COUNT  64

/* Vial layout options: 8 bits (Extra Nav Pads, Split Backspace, Right Shift x2,
   Enter x2, Split Space, ISO Left Shift), sized as in the xwhatsit FSSK firmware. */
#define VIA_EEPROM_LAYOUT_OPTIONS_SIZE 2

/* WCASS matrix order, so that the xwhatsit/WCASS FSSK Vial definition and saved
   layouts apply as they are. The FSSK's 15 matrix columns use the common WCASS
   column map of common.c (matrix column n = controller column n). */
#define MATRIX_FORMAT_WCASS
#define BOARD_MODEL_IS_FSSK

#define NB_CAL_BINS          3
#define ACTIVATION_OFFSETS  {10, 10, 10}

#define CONTROLLER_ROWS     8
#define CONTROLLER_COLS     16

/* Rotary encoder on J9: A = GP37, B = GP38 (keyboard.json), 10k pull-up + 100 nF on the
   board. The push button on GP39 has no external pull-up: it is read with the internal
   pull-up and shown as a key at matrix [0, 0], a position the FSSK leaves unused, so
   Vial can remap it like any key and QMK debounces it like the capacitive keys. */
#define LEYDEN_JAR_EXTRA_KEY_PIN GP39
#define LEYDEN_JAR_EXTRA_KEY_ROW 0
#define LEYDEN_JAR_EXTRA_KEY_COL 0

/* TFT display on J7 (ST7789, 240x240, 1.54"), SPI1 on GP30 (SCK) / GP31 (MOSI).
   No MISO: no free pin has the SPI1 RX function, and the display doesn't need it.
   Pads at 4 mA without fast slew, to keep the edges soft on a ribbon cable to the display
   (R14/R15 33R source termination on the board). */
#define SPI_DRIVER        SPID1
#define SPI_SCK_PIN       GP30
#define SPI_MOSI_PIN      GP31
#define SPI_MISO_PIN      NO_PIN
#define SPI_SCK_PAL_MODE  (PAL_MODE_ALTERNATE_SPI | PAL_RP_PAD_DRIVE4)
#define SPI_MOSI_PAL_MODE (PAL_MODE_ALTERNATE_SPI | PAL_RP_PAD_DRIVE4)

#define LCD_CS_PIN  GP33
#define LCD_DC_PIN  GP34
#define LCD_RST_PIN GP35
/* LCD_BLK on GP36: QMK backlight feature (keyboard.json, pin GP36, PWM driver), so the
   brightness has levels, BL_* keycodes, a Vial slider, is saved in EEPROM and goes off
   while the host sleeps. GP36 is PWM slice 10, channel A (RP2350B: GPIO 32-47 = slices 8-11).
   QMK fixes the RP PWM counter at 1 MHz; a 100-tick period gives 10 kHz with 100 duty
   steps, enough for the lowest of 10 levels to stay on after QMK's CIE curve (a 25 kHz,
   40-tick setting would turn level 1 off). On most modules BLK only drives a transistor,
   but the backlight current itself (20-40 mA) is switched on the 3V3 reference rail at
   this rate: check the matrix levels with backlight dimmed vs full once in a keyboard. */
#define BACKLIGHT_PWM_DRIVER  PWMD10
#define BACKLIGHT_PWM_CHANNEL RP2040_PWM_CHANNEL_A
#define BACKLIGHT_PWM_PERIOD  100

#define LCD_WIDTH    240
#define LCD_HEIGHT   240
#define LCD_ROTATION QP_ROTATION_0
/* SPI clock = clk_peri (150 MHz) / divisor, divisor rounded up to a power of 2:
   8 -> 18.75 MHz. Try 16 (9.4 MHz) if the picture is garbled, 4 (37.5 MHz) to go faster. */
#define LCD_SPI_DIVISOR 8
#define LCD_SPI_MODE    3

/* Keep the panel on: no Quantum Painter inactivity timeout on a test board. */
#define QUANTUM_PAINTER_DISPLAY_TIMEOUT 0

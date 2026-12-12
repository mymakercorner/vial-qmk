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

#include_next <mcuconf.h>

#undef RP_I2C_USE_I2C0
#define RP_I2C_USE_I2C0 TRUE

#undef RP_I2C_USE_I2C1
#define RP_I2C_USE_I2C1 FALSE

/* TFT display (GP30 SCK / GP31 MOSI are SPI1 pins) */
#undef RP_SPI_USE_SPI1
#define RP_SPI_USE_SPI1 TRUE

/* TFT backlight PWM on GP36 = slice 10, channel A */
#undef RP_PWM_USE_PWM10
#define RP_PWM_USE_PWM10 TRUE

/* Leyden Jar V2 flash: 8 MB (P25Q64SH / W25Q64JV class). The EFL driver and the
   wear-leveling EEPROM (top of flash) use it; the ChibiOS RP2350 default is 4 MB. */
#define RP_FLASH_SIZE (8U * 1024U * 1024U)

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

/* Leyden Jar V2 (RP2350B) flash bring-up firmware.
 *
 * Runs on the bare controller (no keyboard needed) and prints to the QMK console
 * (QMK Toolbox, or `qmk console`):
 *   - reset reason (POWMAN CHIP_RESET, WATCHDOG REASON),
 *   - the XIP read mode the bootrom left in QMI M0 (no boot2 in ChibiOS),
 *   - JEDEC ID (9Fh), SR1/SR2/SR3 (05h/35h/15h), unique ID (4Bh), SFDP header (5Ah),
 *   - a boot counter kept in the wear-leveling EEPROM (the QMK/Vial write path),
 *   - a 4 KB sector at 4 MB: was the previous boot's pattern retained, then
 *     erase / program / read back (cached and uncached XIP) with a new pattern.
 *
 * Commands, given by toggling a lock key on any keyboard of the PC (the host sends
 * the lock state to every keyboard), N toggles within about 1 s:
 *   Num Lock    x3  report + sector test again
 *   Scroll Lock x3  watchdog reset (direct trigger, PSM WDSEL set as pico-sdk does)
 *   Scroll Lock x4  system reset (NVIC_SystemReset, what QMK's soft reset does)
 *   Scroll Lock x5  jump to the BOOTSEL USB bootloader (QMK bootloader_jump, bootrom reboot API)
 *   Scroll Lock x6  bootrom reboot API, type NORMAL, with PSM WDSEL set first (diagnostic)
 *   Caps Lock   x3  set QE (SR2 bit 1, non-volatile), then reset to see EBh quad
 *   Caps Lock   x5  clear QE (back to the factory state)
 */

#include QMK_KEYBOARD_H
#include <string.h>
#include "hal.h"
#include "print.h"
#include "eeconfig.h"
#include "bootloader.h"

#define RAMFUNC __attribute__((noinline, section(".ramtext")))
#define FT_INLINE static inline __attribute__((always_inline))

#define FT_FLASH_XIP_BASE     0x10000000U
#define FT_FLASH_NOCACHE_BASE 0x14000000U /* XIP uncached, non-allocating alias */
#define FT_SECTOR_SIZE        4096U
#define FT_TEST_OFFSET        0x400000U /* 4 MB: upper half, far from code and EEPROM */
#define FT_TEST_SECTOR        (FT_TEST_OFFSET / FT_SECTOR_SIZE)
#define FT_MAGIC              0x54534C46U /* "FLST" */

#define FT_POWMAN_CHIP_RESET  (*(volatile uint32_t *)((uint32_t)POWMAN + 0x2CU))

/*===========================================================================*/
/* Raw flash commands through QMI direct mode, run from RAM with XIP off.    */
/*===========================================================================*/

typedef struct {
    uint8_t tx[8];
    uint8_t tx_len;
    uint8_t rx_len;
    bool    wait_ready; /* poll 05h until WIP clears, after the command */
    uint8_t rx[24];
} ft_txn_t;

FT_INLINE bool ft_timeout(uint32_t start, uint32_t us) {
    return (uint32_t)(TIMER0->TIMERAWL - start) > us;
}

FT_INLINE void ft_cs(QMI_TypeDef *qmi, bool low) {
    if (low) {
        qmi->DIRECT_CSR |= QMI_DIRECT_CSR_ASSERT_CS0N;
    } else {
        qmi->DIRECT_CSR &= ~QMI_DIRECT_CSR_ASSERT_CS0N;
    }
    (void)qmi->DIRECT_CSR;
}

FT_INLINE bool ft_xfer(QMI_TypeDef *qmi, uint8_t out, uint8_t *in) {
    uint32_t start = TIMER0->TIMERAWL;

    while ((qmi->DIRECT_CSR & QMI_DIRECT_CSR_TXFULL) != 0U) {
        if (ft_timeout(start, 1000U)) {
            return false;
        }
    }
    qmi->DIRECT_TX = out;
    while ((qmi->DIRECT_CSR & QMI_DIRECT_CSR_RXEMPTY) != 0U) {
        if (ft_timeout(start, 1000U)) {
            return false;
        }
    }
    *in = (uint8_t)qmi->DIRECT_RX;
    return true;
}

FT_INLINE void ft_drain(QMI_TypeDef *qmi) {
    uint32_t start = TIMER0->TIMERAWL;

    while ((qmi->DIRECT_CSR & QMI_DIRECT_CSR_BUSY) != 0U) {
        if ((qmi->DIRECT_CSR & QMI_DIRECT_CSR_RXEMPTY) == 0U) {
            (void)qmi->DIRECT_RX;
        }
        if (ft_timeout(start, 1000U)) {
            break;
        }
    }
    while ((qmi->DIRECT_CSR & QMI_DIRECT_CSR_RXEMPTY) == 0U) {
        (void)qmi->DIRECT_RX;
    }
}

/* Everything between the XIP-off and XIP-on points must run from RAM: no calls to
   flash code (memcpy included), no switch jump tables, data on the stack only. */
RAMFUNC static bool ft_run_txns_ex(ft_txn_t *t, unsigned n, bool reset_after) {
    QMI_TypeDef *qmi     = QMI;
    uint32_t     primask = __get_PRIMASK();
    bool         ok      = true;
    uint8_t      in      = 0U;

    __disable_irq();

    ft_drain(qmi);
    qmi->DIRECT_CSR = QMI_DIRECT_CSR_EN | QMI_DIRECT_CSR_CLKDIV(6U);
    ft_drain(qmi);

    for (unsigned k = 0U; ok && (k < n); k++) {
        ft_txn_t *x     = &t[k];
        unsigned  total = (unsigned)x->tx_len + (unsigned)x->rx_len;

        ft_cs(qmi, true);
        for (unsigned i = 0U; ok && (i < total); i++) {
            ok = ft_xfer(qmi, (i < x->tx_len) ? x->tx[i] : 0U, &in);
            if (i >= x->tx_len) {
                x->rx[i - x->tx_len] = in;
            }
        }
        ft_cs(qmi, false);

        if (ok && x->wait_ready) {
            /* XIP can't come back while the chip is busy: poll for up to 2 s. */
            uint32_t start = TIMER0->TIMERAWL;
            uint8_t  sr    = 1U;
            do {
                ft_cs(qmi, true);
                ok = ft_xfer(qmi, 0x05U, &in) && ft_xfer(qmi, 0U, &sr);
                ft_cs(qmi, false);
                if (ft_timeout(start, 2000000U)) {
                    ok = false;
                }
            } while (ok && ((sr & 1U) != 0U));
        }
    }

    ft_drain(qmi);
    qmi->DIRECT_CSR = 0U;

    if (reset_after) {
        /* The XIP read mode may no longer match the chip (QE cleared while XIP
           runs EBh quad): reset from RAM, the bootrom picks a mode again. */
        PSM->WDSEL     = RP_PSM_WDSEL_ALL_BITS & ~(PSM_ANY_ROSC | PSM_ANY_XOSC);
        WATCHDOG->CTRL = WATCHDOG_CTRL_TRIGGER;
        while (true) {
        }
    }

    __set_PRIMASK(primask);

    return ok;
}

static bool ft_run_txns(ft_txn_t *t, unsigned n) {
    return ft_run_txns_ex(t, n, false);
}

static void ft_txn_set(ft_txn_t *x, const uint8_t *tx, uint8_t tx_len, uint8_t rx_len, bool wait_ready) {
    memset(x, 0, sizeof(*x));
    memcpy(x->tx, tx, tx_len);
    x->tx_len     = tx_len;
    x->rx_len     = rx_len;
    x->wait_ready = wait_ready;
}

/*===========================================================================*/
/* State captured at boot.                                                   */
/*===========================================================================*/

static uint32_t boot_chip_reset;
static uint32_t boot_wd_reason;
static uint32_t boot_m0_timing;
static uint32_t boot_m0_rfmt;
static uint32_t boot_m0_rcmd;
static uint32_t boot_count;
static bool     boot_count_ok;
static char     retained_msg[64];

static uint8_t ft_buf[FT_SECTOR_SIZE];

void keyboard_pre_init_kb(void) {
    boot_chip_reset = FT_POWMAN_CHIP_RESET;
    boot_wd_reason  = WATCHDOG->REASON;
    boot_m0_timing  = QMI->M0_TIMING;
    boot_m0_rfmt    = QMI->M0_RFMT;
    boot_m0_rcmd    = QMI->M0_RCMD;
    keyboard_pre_init_user();
}

/*===========================================================================*/
/* Report helpers.                                                           */
/*===========================================================================*/

static void print_hex(const uint8_t *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        uprintf("%02X ", p[i]);
    }
    uprintf("\n");
}

static const char *read_cmd_name(uint8_t cmd) {
    if (cmd == 0x03U) return "03h serial read";
    if (cmd == 0x0BU) return "0Bh fast read (serial)";
    if (cmd == 0xBBU) return "BBh dual I/O";
    if (cmd == 0xEBU) return "EBh quad I/O";
    return "unknown";
}

static const char *chip_name(uint8_t mf) {
    if (mf == 0xEFU) return "Winbond";
    if (mf == 0x85U) return "Puya";
    if (mf == 0x68U) return "Boya";
    return "unknown maker";
}

static void report_reset(void) {
    static const struct {
        uint32_t    bit;
        const char *name;
    } bits[] = {
        {1U << 16, "POR"},           {1U << 17, "BOR"},           {1U << 18, "RUN pin low"},
        {1U << 19, "debug port req"}, {1U << 21, "rescue"},       {1U << 22, "watchdog (powman async)"},
        {1U << 23, "watchdog (powman)"}, {1U << 24, "watchdog (swcore)"}, {1U << 25, "swcore powerdown"},
        {1U << 26, "glitch detect"}, {1U << 27, "hazard3 sys reset req"}, {1U << 28, "watchdog (PSM)"},
    };

    uprintf("Reset: CHIP_RESET=%08lX WATCHDOG_REASON=%08lX ->", (unsigned long)boot_chip_reset, (unsigned long)boot_wd_reason);
    for (unsigned i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
        if (boot_chip_reset & bits[i].bit) {
            uprintf(" [%s]", bits[i].name);
        }
    }
    if (boot_wd_reason & 1U) uprintf(" [wd timer]");
    if (boot_wd_reason & 2U) uprintf(" [wd force]");
    uprintf("\n");
}

static void report_xip_mode(void) {
    uint8_t cmd    = (uint8_t)(boot_m0_rcmd & 0xFFU);
    uint8_t clkdiv = (uint8_t)(boot_m0_timing & 0xFFU);

    uprintf("XIP (bootrom): M0_TIMING=%08lX M0_RFMT=%08lX M0_RCMD=%08lX\n", (unsigned long)boot_m0_timing, (unsigned long)boot_m0_rfmt, (unsigned long)boot_m0_rcmd);
    uprintf("  read cmd %02Xh = %s, CLKDIV %u (%lu MHz at clk_sys 150 MHz)\n", cmd, read_cmd_name(cmd), clkdiv, (unsigned long)(clkdiv ? 150U / clkdiv : 0U));
}

static bool read_ids(uint8_t *sr1, uint8_t *sr2, bool print) {
    static const uint8_t c9f[] = {0x9F}, c05[] = {0x05}, c35[] = {0x35}, c15[] = {0x15};
    static const uint8_t c4b[] = {0x4B, 0, 0, 0, 0}, c5a[] = {0x5A, 0, 0, 0, 0};
    ft_txn_t             t[6];

    ft_txn_set(&t[0], c9f, 1, 3, false);
    ft_txn_set(&t[1], c05, 1, 1, false);
    ft_txn_set(&t[2], c35, 1, 1, false);
    ft_txn_set(&t[3], c15, 1, 1, false);
    ft_txn_set(&t[4], c4b, 5, 16, false);
    ft_txn_set(&t[5], c5a, 5, 16, false);

    bool ok = ft_run_txns(t, 6);
    *sr1    = t[1].rx[0];
    *sr2    = t[2].rx[0];
    if (!print) {
        return ok;
    }
    if (!ok) {
        uprintf("Flash commands: QMI TIMEOUT\n");
        return false;
    }
    uprintf("JEDEC ID (9Fh): %02X %02X %02X = %s, %lu MB\n", t[0].rx[0], t[0].rx[1], t[0].rx[2], chip_name(t[0].rx[0]), (t[0].rx[2] >= 20U && t[0].rx[2] <= 25U) ? (unsigned long)((1UL << t[0].rx[2]) >> 20) : 0UL);
    uprintf("SR1 (05h)=%02X  SR2 (35h)=%02X -> QE=%u  SR3 (15h)=%02X\n", t[1].rx[0], t[2].rx[0], (t[2].rx[0] >> 1) & 1U, t[3].rx[0]);
    uprintf("Unique ID (4Bh): ");
    print_hex(t[4].rx, 16);
    uprintf("SFDP (5Ah @0):   ");
    print_hex(t[5].rx, 16);
    uprintf("  SFDP signature %s\n", (t[5].rx[0] == 'S' && t[5].rx[1] == 'F' && t[5].rx[2] == 'D' && t[5].rx[3] == 'P') ? "OK" : "MISSING");
    return true;
}

static bool set_qe(bool on) {
    uint8_t sr1, sr2, sr2_new;
    ft_txn_t t[3];
    static const uint8_t c06[] = {0x06}, c35[] = {0x35};

    if (!read_ids(&sr1, &sr2, false)) {
        uprintf("QE: status read failed\n");
        return false;
    }
    sr2_new = on ? (uint8_t)(sr2 | 0x02U) : (uint8_t)(sr2 & ~0x02U);
    uprintf("QE %s: SR1=%02X SR2=%02X -> SR2 %02X\n", on ? "set" : "clear", sr1, sr2, sr2_new);

    if (!on && (QMI->M0_RCMD & 0xFFU) == 0xEBU) {
        /* XIP runs EBh quad, which needs QE=1: once QE is cleared, code can't be
           fetched any more. Write SR2 both ways (31h, then 01h + 2 bytes, same
           value) and reset from RAM; the next report shows the result.
           Called through the delayed action, so the console message is out. */
        uint8_t  c31[] = {0x31, sr2_new}, c01[] = {0x01, sr1, sr2_new};
        ft_txn_t w[4];
        ft_txn_set(&w[0], c06, 1, 0, false);
        ft_txn_set(&w[1], c31, 2, 0, true);
        ft_txn_set(&w[2], c06, 1, 0, false);
        ft_txn_set(&w[3], c01, 3, 0, true);
        ft_run_txns_ex(w, 4, true);
    }

    /* 31h: write SR2 alone. */
    uint8_t c31[] = {0x31, sr2_new};
    ft_txn_set(&t[0], c06, 1, 0, false);
    ft_txn_set(&t[1], c31, 2, 0, true);
    ft_txn_set(&t[2], c35, 1, 1, false);
    bool ok = ft_run_txns(t, 3);
    uprintf("  via 31h: %s, SR2 now %02X\n", ok ? "done" : "TIMEOUT", t[2].rx[0]);
    if (ok && t[2].rx[0] == sr2_new) {
        return true;
    }

    /* 01h with two bytes: SR1 then SR2 (what pico-sdk's boot2_w25q080 sends). */
    uint8_t c01[] = {0x01, sr1, sr2_new};
    ft_txn_set(&t[0], c06, 1, 0, false);
    ft_txn_set(&t[1], c01, 3, 0, true);
    ft_txn_set(&t[2], c35, 1, 1, false);
    ok = ft_run_txns(t, 3);
    uprintf("  via 01h+2 bytes: %s, SR2 now %02X\n", ok ? "done" : "TIMEOUT", t[2].rx[0]);
    return ok && t[2].rx[0] == sr2_new;
}

/*===========================================================================*/
/* Sector test.                                                              */
/*===========================================================================*/

static void fill_pattern(uint32_t seed, uint32_t count) {
    uint32_t *w = (uint32_t *)ft_buf;
    uint32_t  x = seed ? seed : 0x12345678U;

    w[0] = FT_MAGIC;
    w[1] = seed;
    w[2] = count;
    w[3] = ~FT_MAGIC;
    for (unsigned i = 4; i < FT_SECTOR_SIZE / 4U; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        w[i] = x;
    }
}

static unsigned count_diff(const volatile uint8_t *p) {
    unsigned n = 0;
    for (unsigned i = 0; i < FT_SECTOR_SIZE; i++) {
        if (p[i] != ft_buf[i]) n++;
    }
    return n;
}

static void check_retained(void) {
    const volatile uint32_t *w = (const volatile uint32_t *)(FT_FLASH_XIP_BASE + FT_TEST_OFFSET);

    if (w[0] != FT_MAGIC || w[3] != ~FT_MAGIC) {
        snprintf(retained_msg, sizeof(retained_msg), "no pattern from a previous boot (first run?)");
        return;
    }
    uint32_t seed = w[1], count = w[2];
    fill_pattern(seed, count);
    unsigned d = count_diff((const volatile uint8_t *)(FT_FLASH_NOCACHE_BASE + FT_TEST_OFFSET));
    snprintf(retained_msg, sizeof(retained_msg), "pattern of boot #%lu: %s (%u bytes differ)", (unsigned long)count, d ? "FAIL" : "OK", d);
}

static bool sector_test(void) {
    BaseFlash    *flash = (BaseFlash *)&EFLD1;
    flash_error_t err;
    bool          pass = true;
    uint32_t      t0;

    if (eflStart(&EFLD1, NULL) != HAL_RET_SUCCESS) {
        uprintf("Sector test: eflStart FAILED\n");
        return false;
    }

    t0  = timer_read32();
    err = flashStartEraseSector(flash, FT_TEST_SECTOR);
    if (err == FLASH_NO_ERROR || err == FLASH_BUSY_ERASING) {
        err = flashWaitErase(flash);
    }
    uint32_t t_erase = timer_elapsed32(t0);
    flash_error_t verr = flashVerifyErase(flash, FT_TEST_SECTOR);
    uprintf("Sector @%06lX erase: err=%d, %lu ms, blank check %s\n", (unsigned long)FT_TEST_OFFSET, (int)err, (unsigned long)t_erase, verr == FLASH_NO_ERROR ? "OK" : "FAIL");
    pass &= (err == FLASH_NO_ERROR || err == FLASH_BUSY_ERASING) && verr == FLASH_NO_ERROR;

    uint32_t seed = TIMER0->TIMERAWL ^ (boot_count * 2654435761U);
    fill_pattern(seed, boot_count);
    t0  = timer_read32();
    err = flashProgram(flash, FT_TEST_OFFSET, FT_SECTOR_SIZE, ft_buf);
    uint32_t t_prog = timer_elapsed32(t0);

    unsigned d_cached   = count_diff((const volatile uint8_t *)(FT_FLASH_XIP_BASE + FT_TEST_OFFSET));
    unsigned d_uncached = count_diff((const volatile uint8_t *)(FT_FLASH_NOCACHE_BASE + FT_TEST_OFFSET));
    uprintf("Sector program 4 KB: err=%d, %lu ms; read back cached %s (%u), uncached %s (%u)\n", (int)err, (unsigned long)t_prog, d_cached ? "FAIL" : "OK", d_cached, d_uncached ? "FAIL" : "OK", d_uncached);
    pass &= (err == FLASH_NO_ERROR) && d_cached == 0 && d_uncached == 0;

    eflStop(&EFLD1);
    return pass;
}

/*===========================================================================*/
/* Report, commands.                                                         */
/*===========================================================================*/

static void full_report(void) {
    uint8_t sr1, sr2;

    uprintf("\n===== Leyden Jar V2 flash test, boot #%lu (EEPROM counter %s) =====\n", (unsigned long)boot_count, boot_count_ok ? "OK" : "READBACK FAIL");
    report_reset();
    report_xip_mode();
    read_ids(&sr1, &sr2, true);
    uprintf("Retained across the last reset: %s\n", retained_msg);
    bool pass = sector_test();
    uprintf("Sector test: %s\n", pass ? "PASS" : "FAIL");
    uprintf("Commands (toggle N times): Num x3 report | Scroll x3 watchdog reset, x4 system reset, x5 BOOTSEL, x6 bootrom reboot | Caps x3 set QE, x5 clear QE\n");
}

void keyboard_post_init_kb(void) {
    boot_count = eeconfig_read_user() + 1U;
    eeconfig_update_user(boot_count);
    boot_count_ok = (eeconfig_read_user() == boot_count);
    check_retained();
    keyboard_post_init_user();
}

static uint8_t  cnt_num, cnt_caps, cnt_scroll;
static uint32_t last_toggle;

bool led_update_kb(led_t s) {
    static bool  have_prev = false;
    static led_t prev;

    if (have_prev) {
        if (s.num_lock != prev.num_lock) cnt_num++;
        if (s.caps_lock != prev.caps_lock) cnt_caps++;
        if (s.scroll_lock != prev.scroll_lock) cnt_scroll++;
        last_toggle = timer_read32();
    }
    prev      = s;
    have_prev = true;
    return led_update_user(s);
}

enum { ACT_NONE, ACT_WATCHDOG, ACT_SYSRESET, ACT_BOOTSEL, ACT_ROMREBOOT, ACT_QECLEAR };

void housekeeping_task_kb(void) {
    static bool     reported = false;
    static uint32_t last_alive;
    static uint8_t  pending = ACT_NONE;
    static uint32_t pending_at;

    if (!reported && timer_read32() > 4000U) {
        reported = true;
        full_report();
        last_alive = timer_read32();
    }
    if (reported && timer_elapsed32(last_alive) > 10000U) {
        last_alive = timer_read32();
        uprintf("alive: boot #%lu, read cmd %02Xh, uptime %lu s\n", (unsigned long)boot_count, (unsigned)(boot_m0_rcmd & 0xFFU), (unsigned long)(timer_read32() / 1000U));
    }

    if ((cnt_num | cnt_caps | cnt_scroll) && timer_elapsed32(last_toggle) > 1200U) {
        uint8_t n = cnt_num, c = cnt_caps, s = cnt_scroll;
        cnt_num = cnt_caps = cnt_scroll = 0;
        if (n == 3) {
            full_report();
        } else if (c == 5 && (QMI->M0_RCMD & 0xFFU) == 0xEBU) {
            uprintf("QE clear while XIP runs EBh quad: the board resets right after the write, check SR2 and the read cmd in the next report...\n");
            pending = ACT_QECLEAR;
        } else if (c == 3 || c == 5) {
            bool ok = set_qe(c == 3);
            uprintf("QE %s: %s. Reset the board (RUN or replug) to see the bootrom's read mode change.\n", c == 3 ? "set" : "clear", ok ? "OK" : "FAILED");
        } else if (s == 3) {
            uprintf("Watchdog reset (direct trigger), PSM WDSEL was %08lX...\n", (unsigned long)PSM->WDSEL);
            pending = ACT_WATCHDOG;
        } else if (s == 6) {
            uprintf("Bootrom reboot (NORMAL) with PSM WDSEL set first (was %08lX), fn %p...\n", (unsigned long)PSM->WDSEL, rpRomFuncLookupX(RP_ROM_FUNC_REBOOT));
            pending = ACT_ROMREBOOT;
        } else if (s == 4) {
            uprintf("System reset (NVIC)...\n");
            pending = ACT_SYSRESET;
        } else if (s == 5) {
            uprintf("Jumping to BOOTSEL...\n");
            pending = ACT_BOOTSEL;
        }
        pending_at = timer_read32();
    }

    /* Leave the console time to send the message before resetting. */
    if (pending != ACT_NONE && timer_elapsed32(pending_at) > 300U) {
        if (pending == ACT_WATCHDOG) {
            /* As pico-sdk's watchdog_reboot and ChibiOS's WDG driver: the watchdog
               resets nothing unless PSM WDSEL selects the domains (reset value 0). */
            PSM->WDSEL     = RP_PSM_WDSEL_ALL_BITS & ~(PSM_ANY_ROSC | PSM_ANY_XOSC);
            WATCHDOG->CTRL = WATCHDOG_CTRL_TRIGGER;
            while (true) {
            }
        } else if (pending == ACT_QECLEAR) {
            set_qe(false); /* resets from RAM, does not return */
        } else if (pending == ACT_ROMREBOOT) {
            PSM->WDSEL = RP_PSM_WDSEL_ALL_BITS & ~(PSM_ANY_ROSC | PSM_ANY_XOSC);
            int r      = rpRomReboot(RP_ROM_REBOOT2_FLAG_REBOOT_TYPE_NORMAL, 10U, 0U, 0U);
            uprintf("  rpRomReboot returned %d, waiting for the reset...\n", r);
        } else if (pending == ACT_SYSRESET) {
            NVIC_SystemReset();
        } else {
            bootloader_jump();
        }
        pending = ACT_NONE;
    }

    housekeeping_task_user();
}

/*===========================================================================*/
/* No matrix.                                                                */
/*===========================================================================*/

void matrix_init_custom(void) {}

bool matrix_scan_custom(matrix_row_t current_matrix[]) {
    return false;
}

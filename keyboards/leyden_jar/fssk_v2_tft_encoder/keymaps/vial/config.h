#pragma once

#define DYNAMIC_KEYMAP_LAYER_COUNT 3

#define VIAL_KEYBOARD_UID {0x29, 0xA9, 0x2A, 0x4D, 0x72, 0xFD, 0x32, 0xA6}

/* Esc + F1 (WCASS matrix [4,0] and [4,1]) unlock Vial */
#define VIAL_UNLOCK_COMBO_ROWS {4, 4}
#define VIAL_UNLOCK_COMBO_COLS {0, 1}

/* Esc is the bootmagic key */
#define BOOTMAGIC_LITE_ROW 4
#define BOOTMAGIC_LITE_COLUMN 0

#define HAPTIC_OFF_IN_LOW_POWER 1

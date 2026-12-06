# Leyden Jar V2 (RP2350B) flash bring-up firmware: no matrix, results on the QMK console.
CUSTOM_MATRIX = lite

# Same EEPROM path as the real V2 firmware (wear leveling in the RP flash, ChibiOS EFL driver)
EEPROM_DRIVER = wear_leveling
WEAR_LEVELING_DRIVER = embedded_flash

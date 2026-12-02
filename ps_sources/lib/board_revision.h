/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef APPLETINI_BOARD_REVISION_H
#define APPLETINI_BOARD_REVISION_H

#include <stdint.h>

/* Raw straps: bit 0 is MIO16, bit 1 is MIO17. */
typedef enum {
    BOARD_REV_B1 = 0,
    BOARD_REV_UNKNOWN_01 = 1,
    BOARD_REV_UNKNOWN_10 = 2,
    BOARD_REV_A3 = 3
} board_revision_t;

#define BOARD_REV_COMPAT_MARKER "APPLETINI-A3B1-COMPAT-V1"

board_revision_t board_revision_read(void);
board_revision_t board_revision_current(void);
const char *board_revision_name(board_revision_t revision);
int board_revision_publish(void);
int board_revision_park_bus(void);

#endif

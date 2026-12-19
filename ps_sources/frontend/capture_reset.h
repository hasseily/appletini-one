#ifndef CAPTURE_RESET_H
#define CAPTURE_RESET_H

#include <stdint.h>

/* Both HP writers expose capability[31], pending[1], completion[0].
 * Leave the writer disabled on a legacy bitstream or a stalled AXI bus. */
static inline int capture_stop_and_reset(uint32_t enable_reg, uint32_t reset_reg)
{
    REG_WRITE(enable_reg, 0U);
    uint32_t before = REG_READ(reset_reg);
    if (!(before & 0x80000000U) || (before & 2U)) return -1;
    REG_WRITE(reset_reg, 1U);
    for (unsigned poll = 0; poll < 100000U; ++poll) {
        uint32_t status = REG_READ(reset_reg);
        if ((status & 0x80000003U) == (0x80000000U | ((before ^ 1U) & 1U))) return 0;
    }
    return -1;
}

#endif

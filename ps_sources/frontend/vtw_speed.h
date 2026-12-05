#ifndef VTW_SPEED_H
#define VTW_SPEED_H

#include "card_control_regs.h"
#include "vtw_cpu.h"

typedef struct {
    uint8_t mode;
    uint8_t divider;
} vtw_speed_t;

typedef struct {
    uint8_t mode;
    uint8_t divider;
    const char *name;
} vtw_preset_t;

typedef struct {
    const vtw_preset_t *presets;
    int count;
} vtw_ladder_t;

/* The bus controller paces both CPUs from the 133.33 MHz fabric clock.
 * The counter starts at zero on retirement, so 47 gives 48 fabric clocks.
 * The 65816 can retire only on alternate fabric edges and waits for each
 * FIFO reply outside TURBO. The labels are nominal speed settings. */
#define VTW_IIGS_DIVIDER 47U
#define VTW_65816_DEFAULT_SPEED { CARD_CTRL_VTW_SPEED_DIVIDED, VTW_IIGS_DIVIDER }

static inline vtw_ladder_t vtw_speed_ladder(vtw_cpu_t cpu)
{
    static const vtw_preset_t c02[] = {
        { CARD_CTRL_VTW_SPEED_1MHZ,    37U, "1 MHz default" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, 51U, "2.6 MHz" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, 37U, "3.6 MHz (TransWarp)" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, 19U, "7 MHz" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, 10U, "13 MHz (UltraWarp)" },
        { CARD_CTRL_VTW_SPEED_DIVIDED,  5U, "26 MHz" },
        { CARD_CTRL_VTW_SPEED_FULL,    37U, "33 MHz" },
        { CARD_CTRL_VTW_SPEED_TURBO,   37U, "TURBO" },
    };
    static const vtw_preset_t c816[] = {
        { CARD_CTRL_VTW_SPEED_1MHZ,    VTW_IIGS_DIVIDER, "1 MHz" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, VTW_IIGS_DIVIDER, "2.8 MHz (IIgs)" },
        { CARD_CTRL_VTW_SPEED_DIVIDED, 19U, "7 MHz (TransWarp GS)" },
        { CARD_CTRL_VTW_SPEED_DIVIDED,  9U, "14 MHz" },
        { CARD_CTRL_VTW_SPEED_DIVIDED,  4U, "28 MHz" },
        { CARD_CTRL_VTW_SPEED_FULL,    VTW_IIGS_DIVIDER, "33 MHz" },
        { CARD_CTRL_VTW_SPEED_TURBO,   VTW_IIGS_DIVIDER, "TURBO" },
    };
    if (cpu == VTW_CPU_65816) {
        return (vtw_ladder_t){c816, sizeof(c816) / sizeof(c816[0])};
    }
    return (vtw_ladder_t){c02, sizeof(c02) / sizeof(c02[0])};
}

static inline int vtw_preset_index(vtw_ladder_t ladder, uint8_t mode, uint16_t divider)
{
    for (int i = 0; i < ladder.count; ++i) {
        if (ladder.presets[i].mode == mode &&
            (mode != CARD_CTRL_VTW_SPEED_DIVIDED || ladder.presets[i].divider == divider)) {
            return i;
        }
    }
    return -1;
}

#endif

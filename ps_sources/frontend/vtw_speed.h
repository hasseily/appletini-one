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

/* The divider is the length of one guest cycle in 133.33 MHz fabric
 * clocks: 47 gives 2.84 MHz, 5 gives 26.7 MHz and 3 gives 44.4 MHz. The
 * bus controller paces the 65C02 and, from 16 clocks up, the 65816. Under
 * 16 clocks and at 33 MHz the 65816 runs from its own cache and paces
 * itself to the same mean. Divider 3 is the shortest cycle the 65816
 * holds: 2.25 of its 100 MHz clocks, which leaves it time to catch up
 * after a wait. The 65C02 has no such pacer and stops at 33 MHz. The
 * labels are nominal speed settings. */
#define VTW_IIGS_DIVIDER 47U
#define VTW_65816_DEFAULT_SPEED { CARD_CTRL_VTW_SPEED_DIVIDED, VTW_IIGS_DIVIDER }

/* The physical IIgs has its own saved index. Zero keeps the original
 * uncapped cache speed for profiles without this setting. */
typedef struct {
    uint8_t divider;
    const char *name;
} vtw_gs_speed_t;
static const vtw_gs_speed_t vtw_gs_speeds[] = {
    { 0U, "Max (cached)" }, { 130U, "1 MHz" }, { VTW_IIGS_DIVIDER, "2.8 MHz" },
    { 19U, "7 MHz" }, { 9U, "14 MHz" }, { 5U, "28 MHz" },
    { 4U, "33 MHz" }, { 3U, "44.4 MHz" },
};
#define VTW_GS_SPEED_COUNT (sizeof(vtw_gs_speeds) / sizeof(vtw_gs_speeds[0]))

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
        { CARD_CTRL_VTW_SPEED_DIVIDED,  5U, "28 MHz" },
        { CARD_CTRL_VTW_SPEED_FULL,    VTW_IIGS_DIVIDER, "33 MHz" },
        { CARD_CTRL_VTW_SPEED_DIVIDED,  3U, "44.4 MHz" },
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

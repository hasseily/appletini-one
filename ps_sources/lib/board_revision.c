/* SPDX-License-Identifier: GPL-3.0-only */
#include "board_revision.h"
#include "common.h"
#include "sleep.h"

#define SLCR_LOCK             0xF8000004U
#define SLCR_UNLOCK           0xF8000008U
#define SLCR_MIO_PIN_16       0xF8000740U
#define SLCR_MIO_PIN_17       0xF8000744U
#define SLCR_MIO_MUX          0x000000FEU
#define SLCR_MIO_TRI_ENABLE   (1U << 0)
#define SLCR_MIO_PULLUP       (1U << 12)

#define GPIO_DATA_RO_0        0xE000A060U
#define GPIO_DIRM_0           0xE000A204U
#define GPIO_OEN_0            0xE000A208U
#define GPIO_BOARD_SHIFT      16U
#define GPIO_BOARD_MASK       (3U << GPIO_BOARD_SHIFT)

/* Apple control AXI word C6. Bit 3 is the park request on writes and the
 * physical park acknowledgement on reads. The PL latches a valid ID until
 * reset. The park request also stays latched until reset. */
#define BOARD_CTRL_REG        0x40000318U
#define BOARD_CTRL_KEY        0xB01D0000U
#define BOARD_CTRL_KEY_MASK   0xFFFF0000U
#define BOARD_CTRL_VALID      (1U << 2)
#define BOARD_CTRL_PARK       (1U << 3)
#define BOARD_CTRL_RETRIES    1000U
#define BOARD_CTRL_POLL_US    10U

static board_revision_t revision = BOARD_REV_UNKNOWN_10;

board_revision_t board_revision_read(void)
{
    uint32_t first;
    uint32_t second;
    const uint32_t input_pullup = SLCR_MIO_TRI_ENABLE | SLCR_MIO_PULLUP;

    REG_WRITE(GPIO_OEN_0, REG_READ(GPIO_OEN_0) & ~GPIO_BOARD_MASK);
    REG_WRITE(GPIO_DIRM_0, REG_READ(GPIO_DIRM_0) & ~GPIO_BOARD_MASK);
    REG_WRITE(SLCR_UNLOCK, 0x0000DF0DU);
    REG_WRITE(SLCR_MIO_PIN_16,
              (REG_READ(SLCR_MIO_PIN_16) & ~SLCR_MIO_MUX) | input_pullup);
    REG_WRITE(SLCR_MIO_PIN_17,
              (REG_READ(SLCR_MIO_PIN_17) & ~SLCR_MIO_MUX) | input_pullup);
    REG_WRITE(SLCR_LOCK, 0x0000767BU);
    if ((REG_READ(SLCR_MIO_PIN_16) & (SLCR_MIO_MUX | input_pullup)) != input_pullup ||
        (REG_READ(SLCR_MIO_PIN_17) & (SLCR_MIO_MUX | input_pullup)) != input_pullup) {
        revision = BOARD_REV_UNKNOWN_10;
        return revision;
    }

    usleep(100U);
    first = (REG_READ(GPIO_DATA_RO_0) & GPIO_BOARD_MASK) >> GPIO_BOARD_SHIFT;
    usleep(100U);
    second = (REG_READ(GPIO_DATA_RO_0) & GPIO_BOARD_MASK) >> GPIO_BOARD_SHIFT;
    revision = first == second ? (board_revision_t)first : BOARD_REV_UNKNOWN_10;
    return revision;
}

board_revision_t board_revision_current(void)
{
    return revision;
}

const char *board_revision_name(board_revision_t id)
{
    switch (id) {
    case BOARD_REV_A3: return "A3 (11)";
    case BOARD_REV_B1: return "B1 (00)";
    case BOARD_REV_UNKNOWN_01: return "unknown (01)";
    default: return "unknown (10)";
    }
}

int board_revision_publish(void)
{
    const uint32_t value = BOARD_CTRL_KEY | (uint32_t)revision;
    const int valid = revision == BOARD_REV_A3 || revision == BOARD_REV_B1;
    const uint32_t initial = REG_READ(BOARD_CTRL_REG);
    if ((initial & BOARD_CTRL_KEY_MASK) != BOARD_CTRL_KEY)
        return -1;
    if ((initial & BOARD_CTRL_VALID) != 0U) {
        /* A CPU restart without a fabric reset cannot reuse a live handoff. */
        (void)board_revision_park_bus();
        return -1;
    }
    REG_WRITE(BOARD_CTRL_REG, value | BOARD_CTRL_VALID);
    if (!valid)
        return -1;
    for (uint32_t i = 0; i < BOARD_CTRL_RETRIES; ++i) {
        if (REG_READ(BOARD_CTRL_REG) == (value | BOARD_CTRL_VALID))
            return 0;
        usleep(BOARD_CTRL_POLL_US);
    }
    (void)board_revision_park_bus();
    return -1;
}

int board_revision_park_bus(void)
{
    if ((REG_READ(BOARD_CTRL_REG) & BOARD_CTRL_KEY_MASK) != BOARD_CTRL_KEY)
        return -1;
    REG_WRITE(BOARD_CTRL_REG, BOARD_CTRL_KEY | BOARD_CTRL_PARK);
    for (uint32_t i = 0; i < BOARD_CTRL_RETRIES; ++i) {
        if ((REG_READ(BOARD_CTRL_REG) & (BOARD_CTRL_KEY_MASK | BOARD_CTRL_PARK)) ==
            (BOARD_CTRL_KEY | BOARD_CTRL_PARK))
            return 0;
        usleep(BOARD_CTRL_POLL_US);
    }
    return -1;
}

/* Run the production shared-path reservation with fake hardware status. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define COMMON_H
static uint32_t mock_read(uint32_t address);
static void mock_write(uint32_t address, uint32_t value);
#define REG_READ(a) mock_read(a)
#define REG_WRITE(a, v) mock_write(a, v)
#include "../../ps_sources/lib/psdma.c"

static uint32_t hardware_status;
static unsigned reads, writes;
static uint32_t result;
static uint32_t mock_read(uint32_t address)
{
    assert(address == PSDMA_STATUS_REG);
    ++reads;
    return hardware_status;
}
static void mock_write(uint32_t address, uint32_t value)
{
    ++writes;
    if (address == PSDMA_LEN_RW_REG) {
        assert(value == 1016);
        hardware_status = result;
    }
}
void XTime_GetTime(XTime *out) { static XTime now; *out = now++; }

int main(void)
{
    assert(psdma_acquire(PSDMA_OWNER_NONE) == PSDMA_ERR_ARG);
    assert(psdma_current_owner() == PSDMA_OWNER_NONE && reads == 0);
    hardware_status = PSDMA_BUSY_BIT;
    assert(psdma_acquire(PSDMA_OWNER_MEMORY) == PSDMA_ERR_BUSY);
    assert(psdma_current_owner() == PSDMA_OWNER_NONE && reads == 1);
    hardware_status = PSDMA_DONE_BIT;
    assert(psdma_acquire(PSDMA_OWNER_MEMORY) == PSDMA_OK);
    assert(psdma_current_owner() == PSDMA_OWNER_MEMORY && reads == 2);
    assert(psdma_acquire(PSDMA_OWNER_MEMORY) == PSDMA_ERR_OWNED);
    assert(psdma_acquire(PSDMA_OWNER_SMARTPORT) == PSDMA_ERR_OWNED);
    assert(reads == 2);
    assert(psdma_transfer(PSDMA_OWNER_SMARTPORT, 0x20000, 0x100000,
                          8, PSDMA_MC_TO_DDR, 1000, 1000) == PSDMA_ERR_OWNED);
    psdma_release(PSDMA_OWNER_SMARTPORT);
    assert(psdma_current_owner() == PSDMA_OWNER_MEMORY);
    psdma_release(PSDMA_OWNER_MEMORY);
    assert(psdma_current_owner() == PSDMA_OWNER_NONE);
    assert(psdma_acquire(PSDMA_OWNER_SMARTPORT) == PSDMA_OK);
    psdma_release(PSDMA_OWNER_SMARTPORT);
    assert(writes == 0);
    unsigned before = reads;
    const uint32_t invalid[] = {0, 1023, 1024};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        assert(psdma_transfer(PSDMA_OWNER_UART, 0, 0, invalid[i],
                              PSDMA_MC_TO_DDR, 1, 1) == PSDMA_ERR_ARG);
    assert(writes == 0 && reads == before);
    result = PSDMA_DONE_BIT;
    assert(psdma_transfer(PSDMA_OWNER_UART, 0, 0, 1016,
                          PSDMA_MC_TO_DDR, 1, 1) == PSDMA_OK);
    assert(writes == 3);
    result = PSDMA_ERROR_BIT;
    assert(psdma_transfer(PSDMA_OWNER_UART, 0, 0, 1016,
                          PSDMA_MC_TO_DDR, 1, 1) == PSDMA_ERR_ARG);
    puts("PASS shared PSRAM ownership: hardware busy, nested use, owner-only release");
    return 0;
}

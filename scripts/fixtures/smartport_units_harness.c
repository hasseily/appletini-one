/* Run production SmartPort and ProDOS requests up to the response FIFO. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smartport_service.h"
#include "memory_api.h"
#include "glyph_api.h"
#include "net_service.h"
#include "net_transport_test.h"
#include "onewww.h"

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "SmartPort line %d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

typedef int FIL, FATFS;
typedef uint64_t XTime;
static uint32_t family, request_length, origin, ready;
#define XTime_GetTime(p) (*(p) = 0)
#define REG_READ(reg) ((reg) == SP_R_CONTROL ? family : 0U)
#define sp_hw_status() (request_length | origin)
#define sp_drain(buf, max, count) (count) /* request already in g_cmd_buf */
#define sp_ctl(bits) (ready = (bits))
#define sp_response_commit(accel) ((void)(accel))
#define memory_api_hw_prepare(accel) ((void)(accel))
#define memory_api_hw_response_valid() 1

/* These requests should complete without any data transfer or private API. */
static unsigned unexpected(void) { CHECK(0); return 0; }
#define memory_api_status(...) unexpected()
#define glyph_api_status(...) unexpected()
#define onewww_status(...) unexpected()
#define net_service_status(...) unexpected()
#define net_transport_test_status(...) unexpected()
#define memory_api_execute(...) unexpected()
#define glyph_api_execute(...) unexpected()
#define net_service_control(...) unexpected()
#define onewww_control(...) unexpected()
#define sp_vtw_direct_source_eligible(addr, sss) ((void)(addr), (void)(sss), 1U)
#define sp_vtw_direct_read_block(addr, ...) ((void)(addr), unexpected())
#define sp_vtw_direct_write_source(addr, ...) ((void)(addr), unexpected())
#define sp_read_command_block(dev, block, vtw, addr, next) (*(addr) = 0, unexpected())
#define sp_write_block_to_image(...) unexpected()
#define cache_ptr_from_addr(addr) ((void)(addr), g_scratch)
#define sp_crclog_add(...) unexpected()
#define sp_prefetch_next(...) unexpected()
#include "commands.h"

static void request(unsigned protocol, unsigned cmd, unsigned unit, unsigned selector)
{
    family = protocol;
    ready = 0;
    memset(g_cmd_buf, 0, sizeof(g_cmd_buf));
    g_cmd_buf[0] = cmd;
    if (protocol == SP_FAMILY_SP) {
        request_length = 10;
        g_cmd_buf[1] = 3;
        g_cmd_buf[2] = unit;
        g_cmd_buf[5] = selector;
    } else {
        request_length = 6;
        g_cmd_buf[1] = unit;
    }
    if (cmd == 2 && origin == SP_ST_EXEC_VTW) {
        /* The accelerated ROM issues a prefix, then an empty direct write. */
        family |= SP_FAMILY_PREFLIGHT_BIT;
        execute_command();
        CHECK(ready == (SP_CTL_SET_READY | SP_CTL_ACK_EXEC | SP_CTL_CLR_IN | SP_CTL_SET_DIRECT));
        CHECK(g_response_len == 1 && g_response[0] == 0);
        family = protocol;
        request_length = 0;
        memset(g_cmd_buf, 0, sizeof(g_cmd_buf));
    } else if (cmd == 2) {
        request_length += 512;
    }
    execute_command();
    CHECK(ready == (SP_CTL_SET_READY | SP_CTL_ACK_EXEC | SP_CTL_CLR_IN));
    CHECK(!g_vtw_write_preflight.active);
    CHECK(!g_response_overflow);
}

static void error_reply(unsigned protocol, unsigned cmd, unsigned unit, unsigned result)
{
    request(protocol, cmd, unit, 0);
    CHECK(g_response_len == 1 && g_response[0] == result);
}

static void scan(unsigned mounted)
{
    CHECK(smartport_present_mask() == mounted);
    for (unsigned selector = 0; selector <= 3; selector += 3) {
        request(SP_FAMILY_SP, 0, 0, selector);
        unsigned size = selector ? 29 : 8;
        CHECK(g_response_len == size + 3 && g_response[0] == 0);
        CHECK(g_response[1] == size && g_response[2] == 0);
        unsigned count = g_response[3];
        CHECK(count == 8);
        if (selector) {
            CHECK(g_response[11] == 12);
            CHECK(!memcmp(g_response + 12, "Appletini SP    ", 16));
        }
        for (unsigned unit = 1; unit <= count; ++unit) {
            unsigned status_count = g_activity_status_count;
            request(SP_FAMILY_SP, 0, unit, selector);
            size = selector ? 25 : 4;
            CHECK(g_response_len == size + 3 && g_response[0] == 0);
            CHECK(g_response[1] == size && g_response[2] == 0);
            unsigned online = mounted & (1U << (unit - 1));
            CHECK(g_activity_status_count == status_count + !!online);
            CHECK(g_response[3] == (online ? (unit == 5 ? 0xFC : 0xF8) : 0xE8));
            unsigned blocks = g_response[4] | (g_response[5] << 8) | (g_response[6] << 16);
            CHECK(blocks == (online ? 0x10200 + unit : 0));
            if (selector) {
                CHECK(g_response[7] == 12);
                CHECK(!memcmp(g_response + 8, "Appletini HD    ", 16));
            }
            if (!online) {
                error_reply(SP_FAMILY_SP, 1, unit, 0x2F);
                error_reply(SP_FAMILY_SP, 2, unit, 0x2F);
            }
        }
    }
}

int main(void)
{
    for (unsigned vtw = 0; vtw <= 1; ++vtw) {
        origin = vtw ? SP_ST_EXEC_VTW : 0;
        memset(g_devices, 0, sizeof(g_devices));
        scan(0);
        for (unsigned i = 0; i < 8; ++i) {
            g_devices[i].image_open = 1;
            g_devices[i].image_blocks = 0x10201 + i;
            g_devices[i].read_only = i == 4;
        }
        error_reply(SP_FAMILY_SP, 2, 5, 0x2B);
        request(SP_FAMILY_PRODOS, 0, 0x70, 0);
        CHECK(g_response_len == 3 && !g_response[0] && g_response[1] == 0xFF && g_response[2] == 0xFF);
        CHECK(sp_check_block(&g_devices[0], 0x10200, 1) == 0);
        CHECK(sp_check_block(&g_devices[0], 0x10201, 0) == 0x27);
        CHECK(sp_check_block(&g_devices[0], 0x10201, 1) == 0x27);

        /* Ejection leaves the old geometry and write protection in memory.
         * Exercise all gaps, including SP1 + SP5 and SP8 alone. */
        for (unsigned mask = 0; mask < 256; ++mask) {
            for (unsigned i = 0; i < 8; ++i) {
                g_devices[i].image_open = (mask >> i) & 1U;
            }
            scan(mask);
        }

        memset(g_devices, 0, sizeof(g_devices));
        request(SP_FAMILY_SP, 0, 5, 1);
        CHECK(g_response_len == 1 && g_response[0] == 0x21);
        for (unsigned cmd = 0; cmd <= 2; ++cmd) error_reply(SP_FAMILY_SP, cmd, 9, 0x28);
        error_reply(SP_FAMILY_SP, 1, 0, 0x28);
        error_reply(SP_FAMILY_SP, 2, 0, 0x28);
        for (unsigned drive = 0x70; drive <= 0xF0; drive += 0x80) {
            request(SP_FAMILY_PRODOS, 0, drive, 0);
            CHECK(g_response_len == 3 && g_response[0] == 0x2F && !g_response[1] && !g_response[2]);
            error_reply(SP_FAMILY_PRODOS, 1, drive, 0x2F);
            error_reply(SP_FAMILY_PRODOS, 2, drive, 0x2F);
        }
    }
    puts("PASS native and vTW SmartPort discovery across 256 mount masks, offline media and ProDOS");
    return 0;
}

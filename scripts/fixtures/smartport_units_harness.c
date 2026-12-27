#define TEST_SETTINGS_TRANSPORT
#include "smartport_host.h"

static uint8_t disk_block[SP_BLOCK_SIZE];
static uint32_t disk_address;

static int host_read(uint32_t block, uint8_t *buffer)
{
    CHECK(block == disk_address);
    memcpy(buffer, disk_block, SP_BLOCK_SIZE);
    return 0;
}

static int host_write(uint32_t block, const uint8_t *buffer)
{
    CHECK(block == disk_address);
    memcpy(disk_block, buffer, SP_BLOCK_SIZE);
    return 0;
}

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
                CHECK(g_response[3 + 22] == 0xA0);
            }
            if (!online) {
                error_reply(SP_FAMILY_SP, 1, unit, 0x2F);
                error_reply(SP_FAMILY_SP, 2, unit, 0x2F);
            }
        }
    }
}

static void extended(uint8_t cmd, uint8_t unit, uint32_t arg, unsigned len, uint8_t result)
{
    family = SP_FAMILY_SP;
    request_length = len;
    /* A 16-bit shortcut would treat this buffer as bank zero at $4200. */
    uint8_t header[] = {cmd, 3, unit, 0x00, 0x42, 0x09, 0, arg, arg >> 8, arg >> 16, arg >> 24};
    memcpy(g_cmd_buf, header, sizeof(header));
    if (cmd == 0x42) {
        for (unsigned i = 0; i < 512; ++i) g_cmd_buf[11 + i] = (uint8_t)(i ^ (i >> 8));
    }
    execute_command();
    CHECK(ready == (SP_CTL_SET_READY | SP_CTL_ACK_EXEC | SP_CTL_CLR_IN));
    CHECK(!g_response_overflow && !g_vtw_write_preflight.active);
    CHECK(g_response[0] == result);
    if (result || cmd == 0x42) CHECK(g_response_len == 1);
}

static void test_extended(void)
{
    memset(g_devices, 0, sizeof(g_devices));
    g_devices[0].image_open = 1;
    g_devices[0].image_blocks = 0x01234568;
    disk_address = 0x01234567;
    extended(0x40, 0, 0, 8, 0);
    CHECK(g_response_len == 11 && g_response[1] == 8 && g_response[3] == 8);
    extended(0x40, 0, 3, 8, 0);
    CHECK(g_response_len == 32 && g_response[1] == 29 && g_response[3] == 8);
    extended(0x40, 1, 0, 8, 0);
    CHECK(g_response_len == 8 && g_response[1] == 5 && g_response[3] == 0xF8);
    CHECK(le32_load(g_response + 4) == disk_address + 1);
    extended(0x40, 1, 3, 8, 0);
    CHECK(g_response_len == 29 && g_response[1] == 26 && g_response[8] == 12);
    CHECK(!memcmp(g_response + 9, "Appletini HD    ", 16));
    CHECK(g_response[25] == 2 && g_response[26] == 0xA0);
    extended(0x40, 2, 0, 8, 0);
    CHECK(g_response[3] == 0xE8 && !le32_load(g_response + 4));
    extended(0x40, 0, MEMORY_API_SELECTOR, 8, 0x21);
    extended(0x40, 9, 0, 8, 0x28);
    extended(0x41, 2, 0, 11, 0x2F);
    extended(0x42, 1, disk_address + 1, 523, 0x27);
    extended(0x41, 1, disk_address + 1, 11, 0x27);
    g_devices[0].read_only = 1;
    extended(0x42, 1, disk_address, 523, 0x2B);
    g_devices[0].read_only = 0;
    extended(0x40, 1, 0, 7, 0x21);
    extended(0x41, 1, 0, 10, 0x21);
    extended(0x42, 1, 0, 522, 0x21);
    extended(0x42, 1, 0, 524, 0x21);
    extended(0x42, 1, disk_address, 523, 0);
    extended(0x41, 1, disk_address, 11, 0);
    CHECK(g_response_len == 513);
    for (unsigned i = 0; i < 512; ++i) CHECK(g_response[1 + i] == (uint8_t)(i ^ (i >> 8)));
}

int main(void)
{
    for (unsigned vtw = 0; vtw <= 1; ++vtw) {
        origin = vtw ? SP_ST_EXEC_VTW : 0;
        settings_api_reset();
        request(SP_FAMILY_SP, 0, 0, SETTINGS_SELECTOR);
        CHECK(g_response_len == 131 && !g_response[0] && !memcmp(g_response + 3, "ACFG", 4));
        g_cmd_buf[0] = 4;
        g_cmd_buf[10] = 4;
        g_cmd_buf[12] = SETTINGS_VERSION;
        g_cmd_buf[13] = SETTINGS_READ;
        g_cmd_buf[14] = 17;
        request_length = 16;
        execute_command();
        CHECK(g_response_len == 1 && !g_response[0]);
        request(SP_FAMILY_SP, 0, 0, SETTINGS_SELECTOR);
        CHECK(g_response[3 + 15] == 1 && g_response[3 + 96] == 17);
        test_extended();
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
    puts("PASS native and vTW extended SmartPort, 256 mount masks, offline media and ProDOS");
    return 0;
}

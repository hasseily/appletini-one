/* Run production SmartPort and ProDOS requests up to the response FIFO. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smartport_service.h"
#include "memory_api.h"
#include "glyph_api.h"
#include "settings_api.h"
#ifndef TEST_SETTINGS_TRANSPORT
#define settings_api_status(...) unexpected()
#define settings_api_control(...) unexpected()
#endif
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

/* The caller provides block storage. No private API or direct copies. */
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
static int host_read(uint32_t block, uint8_t *buffer);
static int host_write(uint32_t block, const uint8_t *buffer);
#define sp_read_command_block(dev, block, vtw, addr, next) (*(addr) = 0, host_read(block, g_scratch))
#define sp_write_block_to_image(dev, block, buffer) host_write(block, buffer)
#define cache_ptr_from_addr(addr) ((void)(addr), g_scratch)
#define sp_crclog_add(...) ((void)0)
#define sp_prefetch_next(...) unexpected()
#include "commands.h"

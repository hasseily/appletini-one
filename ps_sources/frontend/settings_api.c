/* The SmartPort handler can run from inside the compositor or a save.
 * Only the outer main loop can enter the settings backend. */
#include "settings_api.h"
#include "../image_versions.h"
#include <string.h>

enum { IDLE, BUSY, READY };
enum { BAD_COMMAND = 0x21, BAD_FRAME = 0x22, IN_USE = 0x70 };
typedef struct {
    char key[48], value[48];
    uint16_t id, ticket;
    uint8_t op;
} request_t;

static request_t request;
static settings_reply_t reply;
static uint16_t offset, preview_id;
static uint32_t deadline;
static uint8_t state, result, working, preview_applied;
static uint8_t preview_mode = SETTINGS_NONE;
static char preview_value[sizeof(request.value)];

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void put16(uint8_t *p, uint16_t n)
{
    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
}

static void end_preview(void)
{
    preview_id = 0;
    preview_mode = SETTINGS_NONE;
    preview_applied = 0;
}

void settings_api_reset(void)
{
    state = IDLE;
    request.id = 0;
    offset = 0;
    end_preview();
}

uint8_t settings_api_control(const uint8_t *data, uint16_t len)
{
    if (!data || len < 4) return BAD_FRAME;
    const uint8_t op = data[1];
    const uint16_t id = get16(data + 2);
    if (data[0] != SETTINGS_VERSION || op < SETTINGS_READ || op > SETTINGS_REVERT)
        return BAD_COMMAND;
    if (!id || (op == SETTINGS_READ && len != 4) ||
        (op == SETTINGS_SET && (len < 7 || len > 99)) ||
        (op >= SETTINGS_SELECT && len != 6)) return BAD_FRAME;
    if (working || state == BUSY) return IN_USE;
    if (op == SETTINGS_SELECT) {
        const uint16_t pos = get16(data + 4);
        if (state != READY || id != request.id || pos > reply.length) return BAD_FRAME;
        offset = pos;
        return 0;
    }
    if (state == READY && id == request.id) return BAD_FRAME;
    request_t next = { .id = id, .op = op };
    if (op == SETTINGS_SET) {
        unsigned split = 0;
        for (unsigned i = 4; i < len; ++i) {
            if (data[i] < 33 || data[i] > 126) return BAD_FRAME;
            if (data[i] == '=') {
                if (split) return BAD_FRAME;
                split = i;
            }
        }
        if (split <= 4 || split + 1 >= len || split - 4 >= sizeof(next.key) ||
            len - split - 1 >= sizeof(next.value)) return BAD_FRAME;
        memcpy(next.key, data + 4, split - 4);
        memcpy(next.value, data + split + 1, len - split - 1);
    } else if (op == SETTINGS_KEEP || op == SETTINGS_REVERT) {
        next.ticket = get16(data + 4);
    }
    request = next;
    offset = 0;
    state = BUSY;
    return 0;
}

uint16_t settings_api_status(uint8_t *out)
{
    const char version[] = APPLETINI_FIRMWARE_IMAGE_VERSION_SHORT;
    memset(out, 0, 128);
    memcpy(out, "ACFG", 4);
    out[4] = SETTINGS_VERSION;
    out[15] = state;
    memcpy(out + 16, version, sizeof(version) < 16 ? sizeof(version) : 16);
    put16(out + 96, request.id);
    out[98] = SETTINGS_NONE;
    if (state != READY) return 128;
    const uint16_t remaining = reply.length - offset;
    const uint16_t count = remaining > SETTINGS_CHUNK ? SETTINGS_CHUNK : remaining;
    out[5] = result;
    put16(out + 6, reply.config_version);
    put16(out + 8, reply.length);
    put16(out + 10, offset);
    put16(out + 12, count);
    out[14] = (uint8_t)strlen(reply.message);
    memcpy(out + 32, reply.message, out[14]);
    out[98] = reply.live_speed;
    out[99] = reply.slots;
    out[100] = reply.slots_valid;
    put16(out + 102, preview_id);
    memcpy(out + 128, reply.text + offset, count);
    return 128 + count;
}

uint8_t settings_api_preview_mode(void)
{
    return preview_mode;
}

void settings_api_preview_result(uint8_t applied)
{
    if (!preview_id) return;
    if (applied) {
        preview_applied = 1;
    } else {
        end_preview();
        if (state == READY) {
            result = SETTINGS_FAILED;
            strcpy(reply.message, "Display mode failed. Previous mode restored.");
        }
    }
}

void settings_api_poll(uint32_t now_ms, uint8_t menu_open,
                       settings_backend_t backend, void *ctx)
{
    if (working) return;
    if (preview_id && (menu_open || (int32_t)(now_ms - deadline) >= 0)) {
        end_preview();
        if (state == READY) {
            result = SETTINGS_FAILED;
            strcpy(reply.message, "Resolution reverted.");
        }
    }
    if (state != BUSY) return;
    working = 1;
    memset(&reply, 0, sizeof(reply));
    reply.preview_mode = SETTINGS_NONE;
    reply.live_speed = SETTINGS_NONE;
    uint8_t op = request.op;
    const char *key = request.key, *value = request.value;
    const char *refusal = NULL;
    if (op == SETTINGS_KEEP || op == SETTINGS_REVERT) {
        if (!preview_id || request.ticket != preview_id ||
            (op == SETTINGS_KEEP && !preview_applied)) {
            refusal = "Resolution preview expired or changed.";
        } else {
            key = "video.resolution";
            value = preview_value;
            end_preview();
        }
    } else if (op == SETTINGS_SET && preview_id) {
        refusal = "Keep the resolution or wait for it to revert.";
    }
    if (menu_open && op != SETTINGS_READ) refusal = "Close the Appletini menu first.";
    result = backend(ctx, refusal ? SETTINGS_READ : op, key, value, &reply);
    working = 0;
    /* Reset may have occurred at a nested SmartPort checkpoint. */
    if (state != BUSY) return;
    if (refusal) {
        result = menu_open ? SETTINGS_MENU_OPEN : SETTINGS_LOCKED;
        strcpy(reply.message, refusal);
    }
    if (reply.length > sizeof(reply.text)) {
        reply.length = 0;
        result = SETTINGS_FAILED;
        strcpy(reply.message, "Settings snapshot too large.");
    }
    if (result == SETTINGS_PREVIEW && op == SETTINGS_SET) {
        preview_id = request.id;
        preview_mode = reply.preview_mode;
        strcpy(preview_value, value);
        deadline = now_ms + SETTINGS_PREVIEW_MS;
    }
    reply.message[sizeof(reply.message)-1] = 0;
    state = READY;
}

#ifndef APPLETINI_SETTINGS_API_H
#define APPLETINI_SETTINGS_API_H

#include <stdint.h>

#define SETTINGS_SELECTOR 0x89U
#define SETTINGS_VERSION 2U
#define SETTINGS_CHUNK 384U
#define SETTINGS_TEXT_MAX 4096U
#define SETTINGS_NONE 0xffU
#define SETTINGS_PREVIEW_MS 15000U

enum {
    SETTINGS_READ = 1, SETTINGS_SET, SETTINGS_SELECT, SETTINGS_KEEP, SETTINGS_REVERT
};
enum {
    SETTINGS_OK, SETTINGS_UNKNOWN, SETTINGS_INVALID, SETTINGS_LOCKED,
    SETTINGS_UNSAVED, SETTINGS_MENU_OPEN, SETTINGS_FAILED, SETTINGS_PREVIEW
};

typedef struct {
    char text[SETTINGS_TEXT_MAX];
    char message[63];
    uint16_t length, config_version;
    uint8_t live_speed, slots, slots_valid, preview_mode;
} settings_reply_t;

typedef uint8_t (*settings_backend_t)(void *ctx, uint8_t op, const char *key,
                                      const char *value, settings_reply_t *reply);

void settings_api_reset(void);
uint8_t settings_api_control(const uint8_t *data, uint16_t len);
uint16_t settings_api_status(uint8_t *out);
void settings_api_poll(uint32_t now_ms, uint8_t menu_open,
                       settings_backend_t backend, void *ctx);
uint8_t settings_api_preview_mode(void);
void settings_api_preview_result(uint8_t applied);

#endif

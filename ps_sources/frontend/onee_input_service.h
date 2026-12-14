#ifndef ONEE_INPUT_SERVICE_H
#define ONEE_INPUT_SERVICE_H

#include <stdint.h>
#include "usb_controller_identity.h"

/* HID interfaces and vendor gamepads share these slots. HID keeps its
 * CherryUSB minor number when that slot is free; both transports otherwise
 * use the first free slot for keyboard aggregation and joystick ownership. */
#define ONEE_INPUT_DEVICE_SLOT_COUNT 8U

/* USB keyboard page usages. Left Shift as the default accepts either Shift. */
enum { VTW_KEY_OPEN, VTW_KEY_CLOSED, VTW_KEY_SHIFT, VTW_KEY_CAPS, VTW_KEY_COUNT };
#define VTW_KEY_DEFAULTS { 0xE2U, 0xE6U, 0xE1U, 0x39U }
void onee_input_service_set_vtw_keys(const uint8_t keys[VTW_KEY_COUNT]);
/* Return the Apple session's HID LED mask when it owns the keyboard. */
uint8_t onee_input_service_keyboard_leds(uint8_t *leds);
uint8_t onee_input_service_request_reset(uint8_t cold);

typedef enum {
    ONEE_INPUT_AXIS_X = 0,
    ONEE_INPUT_AXIS_Y,
    ONEE_INPUT_AXIS_Z,
    ONEE_INPUT_AXIS_RX,
    ONEE_INPUT_AXIS_RY,
    ONEE_INPUT_AXIS_RZ,
    ONEE_INPUT_AXIS_SLIDER,
    ONEE_INPUT_AXIS_DIAL,
    ONEE_INPUT_AXIS_WHEEL,
    ONEE_INPUT_AXIS_PAN,
    ONEE_INPUT_AXIS_COUNT
} onee_input_axis_t;

typedef struct {
    uint16_t axis_valid_mask;
    uint8_t buttons_valid;
    /* Mouse/keypad controls remain available only through an explicit mapping. */
    uint8_t generic_axes;
    uint32_t buttons;
    int32_t axis[ONEE_INPUT_AXIS_COUNT];
    int32_t logical_min[ONEE_INPUT_AXIS_COUNT];
    int32_t logical_max[ONEE_INPUT_AXIS_COUNT];
    /* Zero keeps the legacy whole-state report; otherwise update only these bits. */
    uint32_t buttons_mask;
} onee_input_joystick_report_t;

#define ONEE_INPUT_PADDLE_COUNT 4U
#define ONEE_INPUT_JOYSTICK_SENSITIVITY_MIN 25U
#define ONEE_INPUT_JOYSTICK_SENSITIVITY_MAX 200U
#define ONEE_INPUT_JOYSTICK_DEADZONE_MAX 50U

typedef enum {
    ONEE_INPUT_JOYSTICK_SOURCE_AUTO = 0,
    ONEE_INPUT_JOYSTICK_SOURCE_X,
    ONEE_INPUT_JOYSTICK_SOURCE_Y,
    ONEE_INPUT_JOYSTICK_SOURCE_Z,
    ONEE_INPUT_JOYSTICK_SOURCE_RX,
    ONEE_INPUT_JOYSTICK_SOURCE_RY,
    ONEE_INPUT_JOYSTICK_SOURCE_RZ,
    /* Keep Off at 7 for existing settings and callers. */
    ONEE_INPUT_JOYSTICK_SOURCE_OFF = 7,
    ONEE_INPUT_JOYSTICK_SOURCE_SLIDER,
    ONEE_INPUT_JOYSTICK_SOURCE_DIAL,
    ONEE_INPUT_JOYSTICK_SOURCE_WHEEL,
    ONEE_INPUT_JOYSTICK_SOURCE_PAN,
    ONEE_INPUT_JOYSTICK_SOURCE_COUNT
} onee_input_joystick_source_t;

static inline onee_input_axis_t onee_input_joystick_source_axis(uint8_t source)
{
    if (source >= ONEE_INPUT_JOYSTICK_SOURCE_X &&
        source <= ONEE_INPUT_JOYSTICK_SOURCE_RZ) {
        return (onee_input_axis_t)(source - ONEE_INPUT_JOYSTICK_SOURCE_X);
    }
    if (source >= ONEE_INPUT_JOYSTICK_SOURCE_SLIDER &&
        source < ONEE_INPUT_JOYSTICK_SOURCE_COUNT) {
        return (onee_input_axis_t)(ONEE_INPUT_AXIS_SLIDER +
                                  source - ONEE_INPUT_JOYSTICK_SOURCE_SLIDER);
    }
    return ONEE_INPUT_AXIS_COUNT;
}

static inline uint8_t onee_input_joystick_axis_source(onee_input_axis_t axis)
{
    if (axis < ONEE_INPUT_AXIS_SLIDER) {
        return (uint8_t)(ONEE_INPUT_JOYSTICK_SOURCE_X + axis);
    }
    if (axis < ONEE_INPUT_AXIS_COUNT) {
        return (uint8_t)(ONEE_INPUT_JOYSTICK_SOURCE_SLIDER +
                         axis - ONEE_INPUT_AXIS_SLIDER);
    }
    return ONEE_INPUT_JOYSTICK_SOURCE_AUTO;
}

typedef struct {
    uint8_t source;
    uint8_t device; /* 0: first joystick; 1..8: shared USB input slot + 1. */
    /* Zero retains legacy slot selection; saved identities follow the device. */
    usb_controller_identity_t identity;
    uint8_t invert;
    uint8_t deadzone_percent;
    uint16_t sensitivity_percent;
} onee_input_joystick_paddle_config_t;

typedef struct {
    onee_input_joystick_paddle_config_t paddle[ONEE_INPUT_PADDLE_COUNT];
} onee_input_joystick_config_t;

typedef struct {
    uint8_t connected;
    uint8_t generic_axes;
    uint16_t axis_valid_mask;
    uint8_t axis[ONEE_INPUT_AXIS_COUNT];
    uint32_t buttons;
} onee_input_joystick_device_snapshot_t;

typedef struct {
    uint8_t connected;
    uint8_t owner_slot; /* ONEE_INPUT_DEVICE_SLOT_COUNT when disconnected. */
    uint8_t active;     /* Physical-host vTW hardware gate; separate from USB. */
    uint16_t axis_valid_mask;
    uint8_t axis[ONEE_INPUT_AXIS_COUNT];
    uint8_t paddles[ONEE_INPUT_PADDLE_COUNT];
    uint32_t buttons;
    uint8_t connected_mask;
    /* Resolved sources; SLOT_COUNT means disabled or disconnected. */
    uint8_t paddle_slots[ONEE_INPUT_PADDLE_COUNT];
    onee_input_joystick_device_snapshot_t devices[ONEE_INPUT_DEVICE_SLOT_COUNT];
} onee_input_joystick_snapshot_t;

/* The same mapping serves ONE//e and physical-host vTW. Auto defaults to
 * the first joystick and X/Y/Rx/Ry, with Z/Rz fallback for the last two
 * paddles. Each paddle may instead select its own USB slot and axis.
 * A missing explicit device/axis stays centered. Deadzone is a
 * percentage of each half-range around center; sensitivity scales the
 * remaining travel. Snapshot stays live while menu input delivery is blocked. */
void onee_input_service_default_joystick_config(
    onee_input_joystick_config_t *config);
void onee_input_service_set_joystick_config(
    const onee_input_joystick_config_t *config);
void onee_input_service_get_joystick_config(
    onee_input_joystick_config_t *config);
void onee_input_service_get_joystick_snapshot(
    onee_input_joystick_snapshot_t *snapshot);

void onee_input_service_init(void);
void onee_input_service_poll(void);
/* Consume one Ctrl+Alt+Delete edge. The main loop uses this to order the
 * private cold reboot with the SmartPort reset hook before RES# releases. */
uint8_t onee_input_service_take_cold_reboot_request(void);
/* Drop all queued Apple key data after private RES# is asserted. This keeps
 * a key accepted just before Ctrl+Alt+Delete from reaching the new boot. */
void onee_input_service_prepare_cold_reboot(void);

/* HID reports update saved physical state for both input consumers. Keyboard
 * edges and Apple keys reach only an active ONE//e input bridge. The lowest
 * joystick slot supplies raw buttons; each paddle can use a separate slot.
 * Physical-host vTW receives the same mapping when its separate hardware
 * bridge is present and enabled. Each consumer
 * keeps its own session and pending-update state.
 * Ctrl+forward Delete requests a warm Control-Reset; adding Alt requests a
 * cold Control-OpenApple-Reset. The keyboard call returns one while a reset
 * chord consumes forward Delete, until Delete is released, so the normal
 * USB binding path can omit that key. */
uint8_t onee_input_service_keyboard_report(uint8_t slot,
                                           uint8_t modifier,
                                           const uint8_t *keys,
                                           uint32_t key_count);
void onee_input_service_joystick_report(
    uint8_t slot,
    const onee_input_joystick_report_t *report);
void onee_input_service_disconnect(uint8_t slot);
/* Routing/menu changes discard keyboard edges, not saved joystick reports.
 * Blocking releases guest buttons/paddles while keeping preview state live. */
void onee_input_service_release_keyboard(void);
void onee_input_service_set_blocked(uint8_t blocked);
/* True USB teardown clears both keyboard and joystick presence. */
void onee_input_service_release_all(void);

#endif /* ONEE_INPUT_SERVICE_H */

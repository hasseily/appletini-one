#ifndef USB_HID_SERVICE_H
#define USB_HID_SERVICE_H

#include <stdint.h>
#include "usb_controller_identity.h"

typedef uint32_t usb_hid_menu_source_t;

typedef enum {
    USB_HID_MENU_ACTION_NONE = 0,
    USB_HID_MENU_ACTION_OPEN,
    USB_HID_MENU_ACTION_CLOSE,
    USB_HID_MENU_ACTION_LEFT,
    USB_HID_MENU_ACTION_RIGHT,
    USB_HID_MENU_ACTION_ITEM_UP,
    USB_HID_MENU_ACTION_ITEM_DOWN,
    USB_HID_MENU_ACTION_SELECT,
    USB_HID_MENU_ACTION_NEXT_TAB,
    USB_HID_MENU_ACTION_PREV_TAB,
    USB_HID_MENU_ACTION_SCREENSHOT_A2,
    USB_HID_MENU_ACTION_SCREENSHOT_1080P,
    /* Global (outside-menu) virtual-TransWarp speed actions. */
    USB_HID_MENU_ACTION_VTW_SPEED_TOGGLE,
    USB_HID_MENU_ACTION_VTW_SPEED_UP,
    USB_HID_MENU_ACTION_VTW_SPEED_DOWN,
    USB_HID_MENU_ACTION_VTW_SLUG_TOGGLE,
    USB_HID_MENU_ACTION_BACK,
    USB_HID_MENU_ACTION_TOGGLE,
    USB_HID_MENU_ACTION_KEYBOARD
} usb_hid_menu_action_t;

#define USB_HID_VTW_SOURCE_COUNT 4U

#define USB_HID_MENU_SOURCE_NONE 0U
#define USB_HID_MENU_SOURCE_KEY_BASE 0x0100U
#define USB_HID_MENU_SOURCE_KEY_MASK 0x00FFU
#define USB_HID_MENU_SOURCE_GAMEPAD_BASE 0x0200U
#define USB_HID_MENU_SOURCE_GAMEPAD_COUNT 32U

/* Extended keyboard controls use the HID page in the high word and the
 * usage in the low word. Reserve a direction bit for standard-page dials. */
#define USB_HID_MENU_NEGATIVE 0x40000000U
static inline uint8_t usb_hid_menu_source_is_control(usb_hid_menu_source_t source)
{
    const uint16_t page = (uint16_t)(source >> 16);
    const uint16_t usage = (uint16_t)source;
    if (!usage) return 0U;
    switch (page) {
    case 0x4001: return usage == 0x37U || usage == 0x38U;
    case 0x0001: return usage == 0x37U || usage == 0x38U ||
        usage >= 0x80U;
    case 0x0007: return usage >= 256U; /* Extended Keyboard/Keypad usage */
    case 0x0009: /* Button */
    case 0x000b: /* Telephony */
    case 0x000c: /* Consumer */
    case 0x400c: return 1U;
    default: return page >= 0xff00U;
    }
}

typedef struct {
    usb_hid_menu_action_t action;
    usb_hid_menu_source_t source;
    /* Fixed controller controls coexist with an explicit source binding. */
    usb_hid_menu_action_t fixed_action;
    /* Press-time text, including Enter, Backspace and Escape. */
    uint8_t ascii;
} usb_hid_menu_event_t;

typedef struct {
    uint8_t started;
    uint8_t ready;
    uint8_t menu_capture;
    uint8_t onee_fixed_mode;
    uint8_t onee_input_blocked;
    uint8_t active_count;
    uint8_t keyboard_count;
    uint8_t mouse_count;
    uint32_t report_count;
    uint32_t submit_error_count;
    uint32_t transfer_error_count;
    int last_error;
} usb_hid_service_status_t;

usb_hid_menu_source_t usb_hid_menu_source_from_keyboard_usage(uint8_t usage);
uint8_t usb_hid_menu_source_is_keyboard(usb_hid_menu_source_t source);
usb_hid_menu_source_t usb_hid_menu_source_from_gamepad_button(uint8_t button);
uint8_t usb_hid_menu_source_is_gamepad(usb_hid_menu_source_t source);
const char *usb_hid_menu_source_text(usb_hid_menu_source_t source);
int usb_hid_service_init(void);
int usb_hid_service_start(void);
void usb_hid_service_stop(void);
uint8_t usb_hid_service_shutdown_failed(void);
void usb_hid_service_poll(void);
uint32_t usb_hid_service_activity_count(void);
void usb_hid_service_set_sensitivity(uint8_t sensitivity);
/* Each set bit identifies a connected mouse interface in the shared USB slots. */
uint8_t usb_hid_service_mouse_devices(void);
void usb_hid_service_set_mouse_source(const usb_controller_identity_t *source);
void usb_hid_service_set_menu_capture(uint8_t capture);
/* Give name editors text before saved keyboard shortcuts. */
void usb_hid_service_set_text_capture(uint8_t active);
/* Analog motion updates calibration preview without navigating its page.
 * Fixed D-pad and button controls remain available. Binding capture consumes
 * their physical sources before any fixed or saved action can fire. */
void usb_hid_service_set_joystick_preview(uint8_t active);
/* Learn one physical source before its fixed or saved action can fire. */
void usb_hid_service_set_binding_capture(uint8_t active);
void usb_hid_service_set_gamepad_binding_mask(uint32_t mask);
/* ONE//e adds its reserved keyboard controls. Blocking the
 * Apple bridge releases guest input but keeps joystick preview reports live. */
void usb_hid_service_set_onee_fixed_mode(uint8_t enable);
/* Fixed menu keys while ONE//e is OFF. This is UI routing only; it never
 * changes the ONE//e selection, isolation or guest-input policy. */
void usb_hid_service_set_onee_standby_mode(uint8_t enable);
void usb_hid_service_set_onee_input_blocked(uint8_t blocked);
uint8_t usb_hid_service_all_input_released(void);
void usb_hid_service_set_menu_ok_source(usb_hid_menu_source_t source);
void usb_hid_service_set_menu_open_close_source(usb_hid_menu_source_t source);
void usb_hid_service_set_screenshot_sources(usb_hid_menu_source_t a2_source,
                                            usb_hid_menu_source_t full_source);
/* Order: speed toggle, speed up, speed down, slug toggle. */
void usb_hid_service_set_vtw_sources(
    const usb_hid_menu_source_t sources[USB_HID_VTW_SOURCE_COUNT]);
int usb_hid_service_pop_menu_event(usb_hid_menu_event_t *event);
void usb_hid_service_get_status(usb_hid_service_status_t *status);
void usb_hid_service_dump_status(uint32_t uart_base);

#endif /* USB_HID_SERVICE_H */

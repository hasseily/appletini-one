/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from Multitini One 6f2a90286956bf8e4956dfc9b94c94dfc3335b05. */
#ifndef APPLETINI_USB_GAMEPAD_DESCRIPTOR_H
#define APPLETINI_USB_GAMEPAD_DESCRIPTOR_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "usbh_hid.h"

#define APPLETINI_USB_HID_MAX_APPLICATIONS 16U
#define APPLETINI_USB_HID_MAX_COLLECTION_DEPTH 16U
#define APPLETINI_USB_HID_MAX_KEYBOARD_ITEMS 32U
#define APPLETINI_USB_HID_MAX_KEYBOARD_USAGES 128U
#define APPLETINI_USB_HID_NO_APPLICATION UINT8_MAX
enum {
    APPLETINI_USB_HID_APPLICATION_GAMEPAD = 1U,
    APPLETINI_USB_HID_APPLICATION_AXIS = 2U,
    APPLETINI_USB_HID_APPLICATION_RELATIVE = 4U,
    APPLETINI_USB_HID_APPLICATION_HAT = 8U,
    APPLETINI_USB_HID_APPLICATION_KEYBOARD = 16U,
    APPLETINI_USB_HID_APPLICATION_MOUSE = 32U,
    APPLETINI_USB_HID_APPLICATION_BUTTONS = 64U
};
typedef struct {
    uint16_t usage_page, usage;
    uint8_t capabilities;
} appletini_usb_hid_application_t;
/* Local usages and usage ranges share one ordered list in HID. */
typedef struct {
    uint32_t first, last;
} appletini_usb_usage_range_t;
typedef struct {
    struct usbh_hid_report_item item;
    uint8_t usage_index, usage_count, has_keys;
} appletini_usb_hid_keyboard_item_t;
/* LED positions are one-based, excluding the optional report ID byte.
 * Some keyboards put the two indicators in different output reports. */
#define APPLETINI_USB_LED_REPORTS 2U
typedef struct {
    uint8_t id;
    uint16_t bytes, num, caps;
} appletini_usb_led_report_t;
typedef struct {
    appletini_usb_hid_application_t applications[APPLETINI_USB_HID_MAX_APPLICATIONS];
    uint8_t application_count;
    /* Index in applications[], for each retained report_items[] entry. */
    uint8_t field_application[CONFIG_USB_HID_MAX_REPORT_ITEMS];
    /* Keep one chunk per input item, including large selector arrays. */
    appletini_usb_hid_keyboard_item_t keyboard_items[APPLETINI_USB_HID_MAX_KEYBOARD_ITEMS];
    appletini_usb_usage_range_t keyboard_usages[APPLETINI_USB_HID_MAX_KEYBOARD_USAGES];
    uint8_t keyboard_item_count, keyboard_usage_count, has_keyboard_controls;
    /* One-based cache index for each report ID with keyboard inputs. */
    uint8_t keyboard_report_index[256];
    appletini_usb_led_report_t leds[APPLETINI_USB_LED_REPORTS];
    uint8_t led_count;
    uint16_t input_bits[256];
} appletini_usb_hid_descriptor_meta_t;

static inline uint32_t appletini_usb_hid_usage_at(const appletini_usb_usage_range_t *ranges,
    unsigned count, uint32_t index, uint8_t variable)
{
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t span = ranges[i].last - ranges[i].first;
        if (index <= span) return ranges[i].first + index;
        index -= span + 1U;
    }
    return variable && count ? ranges[count - 1U].last : 0U;
}

static inline uint8_t appletini_usb_hid_key_range(const appletini_usb_hid_application_t *app,
    const appletini_usb_usage_range_t *range, uint8_t vendor_button)
{
    const uint16_t page = (uint16_t)(range->first >> 16);
    const uint8_t keyboard_app = (app->capabilities & APPLETINI_USB_HID_APPLICATION_KEYBOARD) ||
        app->usage_page == HID_USAGE_PAGE_CONSUMER || app->usage_page == HID_USAGE_PAGE_TELEPHONY ||
        (app->usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP_CONTROLS && app->usage == HID_DESKTOP_USAGE_CONTROL);
    if (page == HID_USAGE_PAGE_KEYBOARD_KEYPAD) return 1U;
    if (page == HID_USAGE_PAGE_CONSUMER) {
        /* Pointer AC Pan belongs to the existing horizontal scroll path. */
        return keyboard_app || range->first != 0x000c0238U || range->last != range->first;
    }
    if (!keyboard_app) {
        /* A separate vendor interface may declare physical switches. Opaque
         * byte streams on the same kind of interface have no key mapping. */
        return vendor_button && app->usage_page >= 0xff00U && page >= 0xff00U;
    }
    if (page == HID_USAGE_PAGE_BUTTON) {
        /* Axis-bearing devices already expose their buttons as controller bindings. */
        return !(app->capabilities & APPLETINI_USB_HID_APPLICATION_AXIS);
    }
    if (page == HID_USAGE_PAGE_GENERIC_DESKTOP_CONTROLS) {
        return (uint16_t)range->last >= 0x80U ||
            ((uint16_t)range->first <= HID_DESKTOP_USAGE_WHEEL &&
             (uint16_t)range->last >= HID_DESKTOP_USAGE_DIAL);
    }
    return page == HID_USAGE_PAGE_TELEPHONY || page >= 0xff00U;
}

static inline int appletini_usb_hid_retain_keyboard(appletini_usb_hid_descriptor_meta_t *meta,
    const struct usbh_hid_report_item_attribute *globals, uint32_t flags,
    uint32_t offset, const appletini_usb_hid_application_t *app,
    const appletini_usb_usage_range_t *ranges, unsigned count)
{
    const uint8_t vendor_button = globals->report_size == 1U &&
        globals->logical_min == 0 && globals->logical_max == 1 &&
        (flags & (HID_MAINITEM_VARIABLE | HID_MAINITEM_RELATIVE)) == HID_MAINITEM_VARIABLE;
    uint8_t has_keys = 0U, has_controls = 0U;
    for (unsigned i = 0; i < count; ++i) {
        if (!appletini_usb_hid_key_range(app, &ranges[i], vendor_button)) continue;
        if ((ranges[i].first >> 16) == HID_USAGE_PAGE_KEYBOARD_KEYPAD) {
            has_keys |= (uint16_t)ranges[i].first < 256U;
            has_controls |= (uint16_t)ranges[i].last >= 256U;
        } else {
            has_controls = 1U;
        }
    }
    if ((!has_keys && !has_controls) || !globals->report_count) return 0;
    if (meta->keyboard_item_count == APPLETINI_USB_HID_MAX_KEYBOARD_ITEMS ||
        count > APPLETINI_USB_HID_MAX_KEYBOARD_USAGES - meta->keyboard_usage_count) return -1;
    appletini_usb_hid_keyboard_item_t *keyboard = &meta->keyboard_items[meta->keyboard_item_count++];
    if (!meta->keyboard_report_index[globals->report_id])
        meta->keyboard_report_index[globals->report_id] = meta->keyboard_item_count;
    keyboard->item.report_type = HID_REPORT_INPUT;
    keyboard->item.report_flags = (uint16_t)flags;
    keyboard->item.report_bit_offset = offset;
    keyboard->item.attribute = *globals;
    keyboard->usage_index = meta->keyboard_usage_count;
    keyboard->usage_count = (uint8_t)count;
    keyboard->has_keys = has_keys;
    meta->has_keyboard_controls |= has_controls;
    for (unsigned i = 0; i < count; ++i) {
        appletini_usb_usage_range_t range = ranges[i];
        if (!appletini_usb_hid_key_range(app, &range, vendor_button)) {
            /* Keep selector positions for fields routed to a different device. */
            range.last -= range.first;
            range.first = 0U;
        }
        meta->keyboard_usages[meta->keyboard_usage_count++] = range;
    }
    return 0;
}

static inline uint8_t appletini_usb_hid_application_kind(uint32_t usage)
{
    if ((usage >> 16U) != HID_USAGE_PAGE_GENERIC_DESKTOP_CONTROLS) return 0;
    switch ((uint16_t)usage) {
    case HID_DESKTOP_USAGE_JOYSTICK:
    case HID_DESKTOP_USAGE_GAMEPAD:
    case HID_DESKTOP_USAGE_MULTIAXIS: return APPLETINI_USB_HID_APPLICATION_GAMEPAD;
    case HID_DESKTOP_USAGE_KEYBOARD:
    case HID_DESKTOP_USAGE_KEYPAD: return APPLETINI_USB_HID_APPLICATION_KEYBOARD;
    case HID_DESKTOP_USAGE_MOUSE: return APPLETINI_USB_HID_APPLICATION_MOUSE;
    default: return 0;
    }
}

/* Only write complete keyboard LED reports. Even one vendor field on the
 * same report ID would make zeroing the rest of that report unsafe. */
static inline bool appletini_usb_hid_led_fields(appletini_usb_hid_descriptor_meta_t *meta,
    uint8_t app, const struct usbh_hid_report_item_attribute *globals, uint32_t flags,
    uint32_t offset, const appletini_usb_usage_range_t *usages, unsigned count)
{
    if (app >= meta->application_count ||
        !(meta->applications[app].capabilities & APPLETINI_USB_HID_APPLICATION_KEYBOARD) ||
        globals->report_size != 1U || !(flags & HID_MAINITEM_VARIABLE) ||
        (flags & HID_MAINITEM_RELATIVE)) return false;
    for (unsigned i = 0; i < globals->report_count; ++i) {
        const uint32_t usage = appletini_usb_hid_usage_at(usages, count, i, 1U);
        const uint16_t id = (uint16_t)usage;
        if ((usage >> 16) != HID_USAGE_PAGE_LED || id < 1U || id > 5U) return false;
        if (id > 2U) continue;  /* Scroll Lock, Compose and Kana stay off. */
        unsigned n = 0;
        while (n < meta->led_count && meta->leds[n].id != globals->report_id) ++n;
        if (n == APPLETINI_USB_LED_REPORTS) return false;
        if (n == meta->led_count) {
            meta->leds[n].id = globals->report_id;
            ++meta->led_count;
        }
        uint16_t *bit = id == 1U ? &meta->leds[n].num : &meta->leds[n].caps;
        if (*bit != 0U) return false;
        *bit = (uint16_t)(offset + i + 1U);
    }
    return true;
}

/* Discover applications before retaining fields: a wheel can follow hundreds
 * of unrelated keys or precede the application's buttons in another report.
 * Collection ancestry is separate from global Push/Pop. Every main data item
 * advances its own report ID/type offset even when it has no bindable fields. */
static inline int appletini_usb_hid_descriptor_pass(const uint8_t *data,
    uint32_t length, struct usbh_hid_report_info *info,
    appletini_usb_hid_descriptor_meta_t *meta, uint8_t retain)
{
    struct usbh_hid_report_item_attribute globals = {0}, stack[8];
    uint8_t skip_output[256] = {0};
    uint32_t offsets[256][3] = {{0}};
    appletini_usb_usage_range_t usages[64];
    uint32_t usage_min = 0, usage_max = 0;
    unsigned usage_count = 0, stack_count = 0, depth = 0;
    uint8_t ancestry[APPLETINI_USB_HID_MAX_COLLECTION_DEPTH];
    uint8_t application = APPLETINI_USB_HID_NO_APPLICATION, application_count = 0;
    uint8_t have_range = 0;
    for (uint32_t pos = 0; pos < length;) {
        const uint8_t prefix = data[pos++];
        if (prefix == 0xfeU) {
            if (length - pos < 2U || data[pos] > length - pos - 2U) return -1;
            pos += (uint32_t)data[pos] + 2U;
            continue;
        }
        unsigned size = prefix & 3U;
        if (size == 3U) size = 4U;
        if (size > length - pos) return -1;
        uint32_t value = 0;
        for (unsigned byte = 0; byte < size; ++byte)
            value |= (uint32_t)data[pos + byte] << (8U * byte);
        pos += size;
        const unsigned type = (prefix >> 2U) & 3U, tag = prefix >> 4U;
        if (type == 1U) {
            int32_t signed_value = (int32_t)value;
            if (size != 0U && size < 4U && (value & (UINT32_C(1) << (size * 8U - 1U))))
                signed_value = (int32_t)(value | (UINT32_MAX << (size * 8U)));
            switch (tag) {
            case 0: globals.usage_page = (uint16_t)value; break;
            case 1: globals.logical_min = signed_value; break;
            case 2: globals.logical_max = globals.logical_min < 0 ? signed_value : (int32_t)value; break;
            case 3: globals.physical_min = (uint32_t)signed_value; break;
            case 4: globals.physical_max = value; break;
            case 5: globals.unit_exponent = value; break;
            case 6: globals.unit = value; break;
            case 7: if (value > 32U) return -1; globals.report_size = (uint8_t)value; break;
            case 8:
                if (value == 0U || value > 255U) return -1;
                globals.report_id = (uint8_t)value; info->using_report_id = true; break;
            case 9: if (value > 4096U) return -1; globals.report_count = value; break;
            case 10:
                if (stack_count == 8U) return -1;
                stack[stack_count++] = globals; break;
            case 11:
                if (stack_count == 0U) return -1;
                globals = stack[--stack_count]; break;
            default: return -1;
            }
        } else if (type == 2U) {
            const uint32_t usage = size == 4U ? value :
                ((uint32_t)globals.usage_page << 16U) | value;
            switch (tag) {
            case 0:
                if (usage_count == 64U) return -1;
                usages[usage_count++] = (appletini_usb_usage_range_t){usage, usage}; break;
            case 1: usage_min = usage; have_range = 1; break;
            case 2:
                if (have_range != 1U || usage < usage_min ||
                    (usage >> 16) != (usage_min >> 16) || usage_count == 64U) return -1;
                usage_max = usage;
                have_range = 3U;
                usages[usage_count++] = (appletini_usb_usage_range_t){usage_min, usage};
                break;
            case 3: case 4: case 5: case 7: case 8: case 9: break;
            default: return -1;
            }
        } else if (type == 0U) {
            if (tag == 10U) {
                if (depth == APPLETINI_USB_HID_MAX_COLLECTION_DEPTH) return -1;
                ancestry[depth++] = application;
                if (value == 1U) { /* Application collection. */
                    if (application_count == APPLETINI_USB_HID_MAX_APPLICATIONS) return -1;
                    application = application_count++;
                    if (!retain) {
                        const uint32_t usage = usage_count != 0U ? usages[0].first :
                            (have_range & 1U) != 0U ? usage_min : 0;
                        appletini_usb_hid_application_t *app = &meta->applications[application];
                        app->usage_page = (uint16_t)(usage >> 16U);
                        app->usage = (uint16_t)usage;
                        app->capabilities = appletini_usb_hid_application_kind(usage);
                        meta->application_count = application_count;
                    }
                }
            } else if (tag == 12U) {
                if (depth == 0U) return -1;
                application = ancestry[--depth];
            } else if (tag == 8U || tag == 9U || tag == 11U) {
                const unsigned report_type = tag == 8U ? 0U : tag == 9U ? 1U : 2U;
                uint32_t *offset = &offsets[globals.report_id][report_type];
                const uint32_t bits = globals.report_count * globals.report_size;
                if (bits > 32768U || *offset > 32768U - bits) return -1;
                if (retain && tag == 9U && !(value & HID_MAINITEM_CONSTANT) &&
                    !appletini_usb_hid_led_fields(meta, application, &globals, value,
                                                 *offset, usages, usage_count)) {
                    skip_output[globals.report_id] = 1U;
                }
                if (tag == 8U && (value & HID_MAINITEM_CONSTANT) == 0U &&
                    globals.report_size != 0U && application != APPLETINI_USB_HID_NO_APPLICATION) {
                    appletini_usb_hid_application_t *app = &meta->applications[application];
                    if (retain && appletini_usb_hid_retain_keyboard(meta, &globals, value,
                        *offset, app, usages, usage_count) < 0) return -1;
                    for (uint32_t field = 0; field < globals.report_count; ++field) {
                        const uint32_t usage = appletini_usb_hid_usage_at(usages, usage_count, field, 1U);
                        const uint16_t page = (uint16_t)(usage >> 16U);
                        const uint16_t id = (uint16_t)usage;
                        const uint8_t variable = (value & HID_MAINITEM_VARIABLE) != 0U;
                        const uint8_t relative = (value & HID_MAINITEM_RELATIVE) != 0U;
                        const uint8_t button = page == HID_USAGE_PAGE_BUTTON && !relative &&
                            (variable ? id >= 1U && id <= 32U :
                             have_range == 3U && (usage_min >> 16U) == HID_USAGE_PAGE_BUTTON &&
                             (usage_max >> 16U) == HID_USAGE_PAGE_BUTTON &&
                             (uint16_t)usage_min <= 32U && (uint16_t)usage_max >= 1U);
                        const uint8_t hat = page == HID_USAGE_PAGE_GENERIC_DESKTOP_CONTROLS &&
                            variable && !relative && (id == HID_DESKTOP_USAGE_HATSWITCH ||
                             (id >= HID_DESKTOP_USAGE_DPAD_UP && id <= HID_DESKTOP_USAGE_DPAD_LEFT));
                        const uint8_t axis = variable &&
                            ((page == HID_USAGE_PAGE_GENERIC_DESKTOP_CONTROLS &&
                              id >= HID_DESKTOP_USAGE_X && id <= HID_DESKTOP_USAGE_WHEEL) ||
                             (page == 2U && (id == 0xc4U || id == 0xc5U)) ||
                             (page == 0x0cU && id == 0x0238U)); /* Consumer AC Pan. */
                        if (!button && !axis && !hat) continue;
                        if (!retain) {
                            if (button) app->capabilities |= APPLETINI_USB_HID_APPLICATION_BUTTONS;
                            if (hat) app->capabilities |= APPLETINI_USB_HID_APPLICATION_HAT;
                            if (axis) app->capabilities |= APPLETINI_USB_HID_APPLICATION_AXIS;
                            if (axis && relative) app->capabilities |= APPLETINI_USB_HID_APPLICATION_RELATIVE;
                            continue;
                        }
                        if ((app->capabilities & (APPLETINI_USB_HID_APPLICATION_GAMEPAD |
                            APPLETINI_USB_HID_APPLICATION_AXIS | APPLETINI_USB_HID_APPLICATION_HAT)) == 0U) continue;
                        if (info->report_item_count == CONFIG_USB_HID_MAX_REPORT_ITEMS) return -1;
                        const uint32_t index = info->report_item_count++;
                        struct usbh_hid_report_item *item = &info->report_items[index];
                        item->report_type = HID_REPORT_INPUT;
                        item->report_flags = (uint16_t)value;
                        item->report_bit_offset = *offset + field * globals.report_size;
                        item->attribute = globals;
                        item->attribute.report_count = 1U;
                        item->attribute.usage_page = page;
                        item->attribute.usage_min = variable ? id : (uint16_t)usage_min;
                        item->attribute.usage_max = variable ? id : (uint16_t)usage_max;
                        meta->field_application[index] = application;
                    }
                }
                *offset += bits;
                if (retain && tag == 8U) meta->input_bits[globals.report_id] = (uint16_t)*offset;
            } else return -1;
            usage_count = 0;
            have_range = 0;
            usage_min = usage_max = 0;
        } else return -1;
    }
    if (retain) {
        unsigned kept = 0;
        for (unsigned i = 0; i < meta->led_count; ++i) {
            appletini_usb_led_report_t led = meta->leds[i];
            if (skip_output[led.id] || (!led.id && info->using_report_id)) continue;
            led.bytes = (uint16_t)((offsets[led.id][1] + 7U) / 8U + (led.id != 0U));
            meta->leds[kept++] = led;
        }
        meta->led_count = (uint8_t)kept;
    }
    return stack_count == 0U && depth == 0U ? 0 : -1;
}

/* Retain gamepad controls and axes/buttons from any axis-bearing application,
 * including relative mouse/rotary controls. Keyboard-only auxiliary buttons
 * are not controllers. Metadata preserves collection identity for dispatch. */
static inline int appletini_usb_parse_input_descriptor(const uint8_t *data,
    uint32_t length, struct usbh_hid_report_info *info,
    appletini_usb_hid_descriptor_meta_t *meta)
{
    appletini_usb_hid_descriptor_meta_t local_meta;
    if (info == NULL) return -1;
    if (meta == NULL) meta = &local_meta;
    memset(info, 0, sizeof(*info));
    memset(meta, 0, sizeof(*meta));
    memset(meta->field_application, APPLETINI_USB_HID_NO_APPLICATION, sizeof(meta->field_application));
    if (data == NULL || appletini_usb_hid_descriptor_pass(data, length, info, meta, 0) < 0 ||
        appletini_usb_hid_descriptor_pass(data, length, info, meta, 1) < 0) {
        memset(info, 0, sizeof(*info));
        memset(meta, 0, sizeof(*meta));
        memset(meta->field_application, APPLETINI_USB_HID_NO_APPLICATION, sizeof(meta->field_application));
        return -1;
    }
    return 0;
}

static inline int appletini_usb_parse_gamepad_descriptor(const uint8_t *data,
    uint32_t length, struct usbh_hid_report_info *info)
{
    appletini_usb_hid_descriptor_meta_t meta;
    if (appletini_usb_parse_input_descriptor(data, length, info, &meta) < 0) return -1;
    for (unsigned i = 0; i < meta.application_count; ++i)
        if (meta.applications[i].capabilities & APPLETINI_USB_HID_APPLICATION_GAMEPAD) return 1;
    return 0;
}

#endif

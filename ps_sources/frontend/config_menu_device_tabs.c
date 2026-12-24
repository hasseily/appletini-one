#include "config_menu_internal.h"

#include <stdio.h>

#include "boot_menu_service.h"
#include "card_control_regs.h"   /* CARD_MACHINE_MODE_* */

void config_menu_draw_smartport(uint16_t *fb,
                                const config_menu_t *menu,
                                int x,
                                int y,
                                int w)
{
    char line[160];
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;

    if (menu == NULL) {
        return;
    }

    if (menu->supersprite_enabled != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w,
                                   (uint8_t)(menu->item_focus == 0U),
                                   menu->disk2_activity_visible,
                                   "Show drive activity overlay");
    } else {
        hgr_draw_check_item(fb, x, y, w,
                            (uint8_t)(menu->item_focus == 0U),
                            menu->disk2_activity_visible,
                            "Show drive activity overlay");
    }

    for (uint32_t i = 0U; i < SMARTPORT_DEVICE_COUNT; ++i) {
        if (menu->smartport_slots[i] != 0U &&
            menu->smartport_disk_paths[i][0] != '\0') {
            (void)snprintf(line,
                           sizeof(line),
                           "SP%u: %s",
                           (unsigned)i + 1U,
                           config_menu_basename(menu->smartport_disk_paths[i]));
        } else {
            (void)snprintf(line,
                           sizeof(line),
                           "SP%u: %s",
                           (unsigned)i + 1U,
                           "[EMPTY]");
        }
        if (menu->supersprite_enabled != 0U) {
            hgr_draw_item_dimmed(fb,
                                 x,
                                 y + ((int)i + 1) * row_h,
                                 w,
                                 (uint8_t)(menu->item_focus == (i + 1U)),
                                 line);
        } else {
            hgr_draw_item(fb,
                          x,
                          y + ((int)i + 1) * row_h,
                          w,
                          (uint8_t)(menu->item_focus == (i + 1U)),
                          line,
                          HGR_WHITE);
        }
    }
    if (menu->supersprite_enabled != 0U) {
        hgr_draw_check_item_dimmed(
            fb,
            x,
            y + ((int)SMARTPORT_DEVICE_COUNT + 1) * row_h,
            w,
            (uint8_t)(menu->item_focus == SMARTPORT_DEVICE_COUNT + 1U),
            menu->sp_ramdisk_enabled,
            "RAM32: 32MB volatile ram disk");
    } else {
        hgr_draw_check_item(
            fb,
            x,
            y + ((int)SMARTPORT_DEVICE_COUNT + 1) * row_h,
            w,
            (uint8_t)(menu->item_focus == SMARTPORT_DEVICE_COUNT + 1U),
            menu->sp_ramdisk_enabled,
            "RAM32: 32MB volatile ram disk");
    }

    hgr_draw_check_item(
        fb,
        x,
        y + ((int)SMARTPORT_DEVICE_COUNT + 3) * row_h,
        w,
        (uint8_t)(menu->item_focus == SMARTPORT_DEVICE_COUNT + 2U),
        menu->supersprite_enabled,
        "SuperSprite VDP + PSG (Slot 7, disables SmartPort)");
}

static void config_menu_gamepad_buttons_text(char *text, size_t size,
                                              uint32_t buttons)
{
    size_t used = 0U;
    if (size == 0U) {
        return;
    }
    text[0] = '\0';
    for (unsigned button = 0U; button < 32U; ++button) {
        if ((buttons & (1UL << button)) != 0U) {
            int count = snprintf(text + used, size - used, "%s%u",
                                  used != 0U ? " " : "", button + 1U);
            if (count < 0 || (size_t)count >= size - used) {
                return;
            }
            used += (size_t)count;
        }
    }
    if (used == 0U) {
        (void)snprintf(text, size, "None");
    }
}

static void config_menu_draw_joystick(uint16_t *fb,
                                      const config_menu_t *menu,
                                      int x, int y, int w)
{
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;
    const int controls_w = (w * 5) / 8;
    const int preview_x = x + controls_w + 24;
    const int preview_w = w - controls_w - 24;
    const onee_input_joystick_paddle_config_t *config =
        &menu->joystick_config.paddle[menu->joystick_paddle];
    static const char *const defaults[] = { "X", "Y", "RX / Z", "RY / RZ" };
    onee_input_joystick_snapshot_t snapshot;
    char line[128];
    char value[32];

    onee_input_service_get_joystick_snapshot(&snapshot);
    const unsigned selected_slot = usb_controller_identity_resolve(
        &config->identity, config->device, snapshot.connected_mask);
    const onee_input_joystick_device_snapshot_t *device =
        selected_slot < ONEE_INPUT_DEVICE_SLOT_COUNT ?
            &snapshot.devices[selected_slot] : NULL;
    const uint8_t device_connected = device != NULL && device->connected;
    usb_controller_device_t controller;
    const uint8_t named_device = device_connected &&
        usb_controller_identity_get((uint8_t)selected_slot, &controller) && controller.name[0];
    const uint8_t standalone =
        menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING;
    const uint8_t physical_iigs = !standalone &&
        boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS;
    const uint8_t available = standalone || (!physical_iigs && snapshot.active);
    cmui_title(fb, x, y, "Joystick / Paddles");
    if (snapshot.connected_mask != 0U) {
        unsigned offset = (unsigned)snprintf(line, sizeof(line), "Connected USB inputs:");
        for (unsigned slot = 0U; slot < ONEE_INPUT_DEVICE_SLOT_COUNT; ++slot) {
            if ((snapshot.connected_mask & (1U << slot)) != 0U) {
                offset += (unsigned)snprintf(line + offset, sizeof(line) - offset,
                                             " %u", slot + 1U);
            }
        }
    } else {
        (void)snprintf(line, sizeof(line), "No USB controller connected");
    }
    cmui_caption(fb, x, y + row_h, w, line);
    cmui_text_clipped(fb, x, y + 2 * row_h, w,
                      standalone ? "Available in standalone ONE//e" :
                      physical_iigs ? "USB joystick input unavailable on IIgs" :
                      snapshot.active ? "Available with TransWarp" :
                          "Unavailable: TransWarp is not active",
                      available ? CMUI_COLOR_SUCCESS : CMUI_COLOR_WARN,
                      CMUI_COLOR_BG, CMUI_BODY_SCALE);
    y += 3 * row_h;
    (void)snprintf(value, sizeof(value), "Paddle %u", (unsigned)menu->joystick_paddle + 1U);
    hgr_draw_value_item(fb, x, y, controls_w, menu->joystick_focus == 0U,
                        "Apple paddle:", value);
    if (config->device == 0U) {
        if (device_connected) {
            (void)snprintf(value, sizeof(value), "Auto (Input %u)", selected_slot + 1U);
        } else {
            (void)snprintf(value, sizeof(value), "Auto (unavailable)");
        }
    } else if (usb_controller_identity_valid(&config->identity)) {
        if (device_connected) {
            (void)snprintf(value, sizeof(value), "Input %u (saved device)", selected_slot + 1U);
        } else {
            (void)snprintf(value, sizeof(value), "Saved device (unavailable)");
        }
    } else {
        (void)snprintf(value, sizeof(value), "Input %u (%s)", (unsigned)config->device,
                       device_connected ? "connected" : "unavailable");
    }
    if (named_device) {
        (void)snprintf(value, sizeof(value), "%s %u: %.*s%s",
                       config->device == 0U ? "Auto" : "Input", selected_slot + 1U,
                       usb_controller_identity_valid(&config->identity) ? 14 : 20,
                       controller.name,
                       usb_controller_identity_valid(&config->identity) ? " (saved)" : "");
    }
    hgr_draw_value_item(fb, x, y + row_h, controls_w, menu->joystick_focus == 1U,
                        "Source device:", value);
    if (config->source == ONEE_INPUT_JOYSTICK_SOURCE_AUTO) {
        (void)snprintf(value, sizeof(value), "Auto (%s)", defaults[menu->joystick_paddle]);
    } else {
        (void)snprintf(value, sizeof(value), "%s", config_menu_joystick_source_text(config->source));
    }
    hgr_draw_value_item(fb, x, y + 2 * row_h, controls_w, menu->joystick_focus == 2U,
                        "Source axis:", value);
    hgr_draw_check_item(fb, x, y + 3 * row_h, controls_w,
                        menu->joystick_focus == 3U, config->invert, "Invert axis");
    (void)snprintf(value, sizeof(value), "%u%%", (unsigned)config->sensitivity_percent);
    cmui_slider(fb, x, y + 4 * row_h, controls_w, menu->joystick_focus == 4U,
                0U, "Sensitivity", "25%", "200%",
                config->sensitivity_percent - 25U, 175U, 75U, value);
    (void)snprintf(value, sizeof(value), "%u%%", (unsigned)config->deadzone_percent);
    cmui_slider(fb, x, y + 5 * row_h, controls_w, menu->joystick_focus == 5U,
                0U, "Deadzone", "0%", "50%", config->deadzone_percent, 50U, 0U, value);
    hgr_draw_item(fb, x, y + 6 * row_h, controls_w, menu->joystick_focus == 6U,
                  "Restore defaults (all four paddles)", HGR_WHITE);
    hgr_draw_item(fb, x, y + 7 * row_h, controls_w, menu->joystick_focus == 7U,
                  "Back to USB", HGR_WHITE);

    /* The USB paddle bridge belongs to the legacy CPU. The IIgs
     * Acceleration tab cannot enable it. */
    if (physical_iigs) {
        cmui_caption(fb, x, y + 8 * row_h, controls_w,
                     "You can test the controller here or use it in ONE//e.");
    } else if (!available) {
        int note_y = y + 8 * row_h;
        if (menu->vtw_enabled) {
            cmui_caption(fb, x, note_y, controls_w,
                         "TransWarp is enabled in settings but is not active.");
            note_y += 28;
        } else {
            cmui_caption(fb, x, note_y, controls_w, menu->usb_owned ?
                         "To enable TransWarp, restart and press A during boot." :
                         "To enable TransWarp, open the TransWarp tab.");
            cmui_caption(fb, x, note_y + 28, controls_w, menu->usb_owned ?
                         "Open TransWarp and turn on \"Accelerate the Apple II\"." :
                         "Turn on \"Accelerate the Apple II\".");
            note_y += 56;
        }
        cmui_caption(fb, x, note_y, controls_w,
                     "You can test and adjust your controller here,");
        cmui_caption(fb, x, note_y + 28, controls_w,
                     "but it cannot control the Apple II until TransWarp is active.");
    }

    /* Keep every preview value in view with the compact menu's longest help. */
    if (cmui_compact_active() != 0U) {
        char raw[ONEE_INPUT_AXIS_COUNT][4];
        (void)snprintf(line, sizeof(line), "P1: %u   P2: %u   P3: %u   P4: %u",
                       (unsigned)snapshot.paddles[0], (unsigned)snapshot.paddles[1],
                       (unsigned)snapshot.paddles[2], (unsigned)snapshot.paddles[3]);
        cmui_compact_entry("Mapped (0-255)", line, 0U, 0U);
        for (unsigned axis = 0U; axis < ONEE_INPUT_AXIS_COUNT; ++axis) {
            if (device_connected && (device->axis_valid_mask & (1U << axis)) != 0U) {
                (void)snprintf(raw[axis], sizeof(raw[axis]), "%u", (unsigned)device->axis[axis]);
            } else {
                (void)snprintf(raw[axis], sizeof(raw[axis]), "--");
            }
        }
        (void)snprintf(line, sizeof(line), "X: %s  Y: %s  Z: %s  RX: %s  RY: %s  RZ: %s",
                       raw[0], raw[1], raw[2], raw[3], raw[4], raw[5]);
        cmui_compact_entry("Raw axes", line, 0U, 0U);
        (void)snprintf(line, sizeof(line), "Slider: %s  Dial: %s  Wheel: %s  Pan: %s",
                       raw[ONEE_INPUT_AXIS_SLIDER], raw[ONEE_INPUT_AXIS_DIAL],
                       raw[ONEE_INPUT_AXIS_WHEEL], raw[ONEE_INPUT_AXIS_PAN]);
        cmui_compact_entry("Extra axes", line, 0U, 0U);
        config_menu_gamepad_buttons_text(line, sizeof(line),
                                         device_connected ? device->buttons : 0U);
        cmui_compact_entry("Input buttons", line, 0U, 0U);
        return;
    }

    cmui_caption(fb, preview_x, y, preview_w, "Live paddle values (0-255)");
    for (unsigned paddle = 0U; paddle < 4U; ++paddle) {
        const int bar_y = y + row_h + (int)paddle * 52;
        const int bar_x = preview_x + 180;
        const int bar_w = preview_w - 192;
        (void)snprintf(line, sizeof(line), "Paddle %u %3u", paddle + 1U, (unsigned)snapshot.paddles[paddle]);
        cmui_text(fb, preview_x, bar_y, line, CMUI_COLOR_TEXT, CMUI_COLOR_BG, CMUI_SMALL_SCALE);
        fb16_fill_rect(fb, bar_x, bar_y + 2, bar_w, 18, CMUI_COLOR_ROW);
        fb16_fill_rect(fb, bar_x, bar_y + 2,
                       (int)((unsigned)bar_w * snapshot.paddles[paddle] / 255U),
                       18, CMUI_COLOR_ACCENT);
        fb16_fill_rect(fb, bar_x + bar_w / 2, bar_y, 1, 22, CMUI_COLOR_MUTED);
    }
    if (selected_slot < ONEE_INPUT_DEVICE_SLOT_COUNT) {
        (void)snprintf(line, sizeof(line), "Raw axes: Input %u%s", selected_slot + 1U,
                       device_connected ? "" : " (unavailable)");
    } else {
        (void)snprintf(line, sizeof(line), "Raw axes: no input connected");
    }
    cmui_caption(fb, preview_x, y + 6 * row_h, preview_w, line);
    for (unsigned axis = 0U; axis < ONEE_INPUT_AXIS_COUNT; ++axis) {
        const unsigned col = axis % 3U;
        const unsigned row = axis / 3U;
        if (device_connected && (device->axis_valid_mask & (1U << axis)) != 0U) {
            (void)snprintf(line, sizeof(line), "%s: %u",
                           config_menu_joystick_source_text(
                               onee_input_joystick_axis_source((onee_input_axis_t)axis)),
                           (unsigned)device->axis[axis]);
        } else {
            (void)snprintf(line, sizeof(line), "%s: --",
                           config_menu_joystick_source_text(
                               onee_input_joystick_axis_source((onee_input_axis_t)axis)));
        }
        cmui_text(fb, preview_x + (int)col * (preview_w / 3),
                  y + 7 * row_h + (int)row * 28, line,
                  CMUI_COLOR_MUTED, CMUI_COLOR_BG, CMUI_SMALL_SCALE);
    }
    (void)snprintf(line, sizeof(line), "Buttons: ");
    config_menu_gamepad_buttons_text(line + 9, sizeof(line) - 9,
                                     device_connected ? device->buttons : 0U);
    cmui_caption(fb, preview_x, y + 10 * row_h, preview_w, line);
}

void config_menu_draw_usb(uint16_t *fb,
                          const config_menu_t *menu,
                          int x,
                          int y,
                          int w)
{
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;

    if (menu == NULL) {
        return;
    }
    if (menu->joystick_page_active) {
        config_menu_draw_joystick(fb, menu, x, y, w);
        return;
    }

    if (menu->sdd_stream_enabled != 0U) {
        hgr_draw_item_dimmed(fb, x, y, w,
                             (uint8_t)(menu->item_focus == 0U),
                             "SD Card Remote Mounting");
    } else {
        hgr_draw_item(fb, x, y, w,
                      (uint8_t)(menu->item_focus == 0U),
                      menu->usb0_sd_remote_active ?
                          "SD Card Remote Mounting [ACTIVE]" :
                          "SD Card Remote Mounting",
                      HGR_WHITE);
    }
    hgr_draw_check_item(fb, x, y + row_h, w,
                        (uint8_t)(menu->item_focus == 1U),
                        menu->sdd_stream_enabled,
                        "SuperDuperDisplay stream (USB0)");
    /* USB1 host (keyboards/mice): a full re-enumeration for devices that
     * were too slow to enumerate at power-on. */
    hgr_draw_item(fb, x, y + (2 * row_h), w,
                  (uint8_t)(menu->item_focus == 2U),
                  "Refresh USB1 devices (re-scan)",
                  HGR_WHITE);
    hgr_draw_item(fb, x, y + (3 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_USB_ITEM_JOYSTICK),
                  "Joystick / Paddles...", HGR_WHITE);
}

void config_menu_draw_applicard(uint16_t *fb,
                                const config_menu_t *menu,
                                int x,
                                int y,
                                int w)
{
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;

    if (menu == NULL) {
        return;
    }

    const uint8_t physical_iigs =
        boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS &&
        menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING;

    hgr_draw_check_item(fb, x, y, w, (uint8_t)(menu->item_focus == 0U),
                        menu->applicard_slot5_enabled, "Enable in Slot 5");
    hgr_draw_value_item(fb, x, y + row_h, w,
                        (uint8_t)(menu->item_focus == 1U),
                        "Processor card:",
                        menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_TRANSPORTER ?
                            "PC Transporter" :
                        menu->slot5_processor == CONFIG_SLOT5_PROCESSOR_AD8088 ?
                            (physical_iigs != 0U ? "ALF AD8088 (blocked on IIgs)" :
                                                    "ALF AD8088 Plus (640K)") :
                            "Z80 Appli-Card");
    hgr_draw_value_item(fb, x, y + (2 * row_h), w,
                        (uint8_t)(menu->item_focus == 2U),
                        "Resource usage:",
                        menu->applicard_resource_max != 0U ?
                            "Maximum" : "Standard");
}

static void hgr_draw_disk2_sound_volume_item(uint16_t *fb,
                                             int x,
                                             int y,
                                             int w,
                                             uint8_t focused,
                                             uint8_t volume)
{
    char value[8];

    if (volume > 10U) {
        volume = 10U;
    }

    (void)snprintf(value, sizeof(value), "%u", (unsigned)volume);
    cmui_slider(fb,
                x,
                y,
                w,
                focused,
                0U,
                "Sound Volume",
                "0",
                "10",
                volume,
                10U,
                5U,
                value);
}

static uint8_t config_menu_disk2_read_only(const config_menu_t *menu, uint8_t drive)
{
    if (menu == NULL ||
        drive >= 2U ||
        menu->disk2_disk_paths[drive][0] == '\0' ||
        menu->platform.get_disk2_image_read_only == NULL) {
        return 0U;
    }
    return (menu->platform.get_disk2_image_read_only(menu->platform.ctx, drive) != 0U) ?
        1U : 0U;
}

static void hgr_draw_disk2_image_item(uint16_t *fb,
                                      int x,
                                      int y,
                                      int w,
                                      uint8_t focused,
                                      const char *label,
                                      const char *name,
                                      uint8_t locked)
{
    const uint32_t bg = focused ? CMUI_COLOR_ROW_ACTIVE : CMUI_COLOR_ROW;
    const uint32_t fg = focused ? CMUI_COLOR_TEXT : CMUI_COLOR_MUTED;

    if (cmui_compact_active() != 0U) {
        char value[CONFIG_MENU_PATH_LEN + 16U];
        (void)snprintf(value, sizeof(value), "%s%s", name,
                       locked ? " [read only]" : "");
        cmui_compact_entry(label, value, focused, 0U);
        return;
    }

    hgr_focus_band(fb, x, y, w, focused);
    cmui_text(fb, x + 18, y + 11, label, fg, bg, CMUI_BODY_SCALE);
    cmui_lock(fb, x + 138, y, locked, focused, bg);
    cmui_text_clipped(fb, x + 178, y + 11, w - 196, name,
                      focused ? CMUI_COLOR_ACCENT : CMUI_COLOR_TEXT, bg,
                      CMUI_BODY_SCALE);
}

void config_menu_draw_disk2(uint16_t *fb,
                            const config_menu_t *menu,
                            int x,
                            int y,
                            int w)
{
    char line[160];
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;

    if (menu == NULL) {
        return;
    }

    hgr_draw_check_item(fb, x, y, w, (uint8_t)(menu->item_focus == 0U),
                        menu->disk2_slot6_enabled, "Enable in Slot 6");
    hgr_draw_check_item(fb, x, y + row_h, w, (uint8_t)(menu->item_focus == 1U),
                        menu->disk2_activity_visible,
                        "Show drive activity overlay");

    if (menu->disk2_disk_paths[0][0] != '\0') {
        hgr_draw_disk2_image_item(fb,
                                  x,
                                  y + (row_h * 2),
                                  w,
                                  (uint8_t)(menu->item_focus == 2U),
                                  "Disk 1:",
                                  config_menu_basename(menu->disk2_disk_paths[0]),
                                  config_menu_disk2_read_only(menu, 0U));
    } else {
        (void)snprintf(line, sizeof(line), "Disk 1: %s", "[EMPTY]");
        hgr_draw_item(fb,
                      x,
                      y + (row_h * 2),
                      w,
                      (uint8_t)(menu->item_focus == 2U),
                      line,
                      HGR_WHITE);
    }

    if (menu->disk2_disk_paths[1][0] != '\0') {
        hgr_draw_disk2_image_item(fb,
                                  x,
                                  y + (row_h * 3),
                                  w,
                                  (uint8_t)(menu->item_focus == 3U),
                                  "Disk 2:",
                                  config_menu_basename(menu->disk2_disk_paths[1]),
                                  config_menu_disk2_read_only(menu, 1U));
    } else {
        (void)snprintf(line, sizeof(line), "Disk 2: %s", "[EMPTY]");
        hgr_draw_item(fb,
                      x,
                      y + (row_h * 3),
                      w,
                      (uint8_t)(menu->item_focus == 3U),
                      line,
                      HGR_WHITE);
    }

    if (menu->platform.disk2_fault) {
        for (uint8_t d = 0; d < 2; ++d) {
            if (menu->platform.disk2_fault(d)) {
                snprintf(line, sizeof(line), "Disk %u   Write failed. Select drive for recovery.", d + 1U);
                hgr_draw_item(fb, x, y + row_h * (5 + d), w, 0U, line, HGR_WHITE);
            }
        }
    }
    hgr_draw_disk2_sound_volume_item(fb,
                                     x,
                                     y + (row_h * 4),
                                     w,
                                     (uint8_t)(menu->item_focus == 4U),
                                     menu->disk2_sound_volume);
}

void config_menu_draw_mouse(uint16_t *fb,
                            const config_menu_t *menu,
                            int x,
                            int y,
                            int w)
{
    if (menu == NULL) {
        return;
    }

    hgr_draw_value_item(fb, x, y, w, (uint8_t)(menu->item_focus == 0U),
                        "Card", config_menu_slot2_card_text(menu->slot2_card));
    if (menu->slot2_card == SLOT2_CARD_MOUSE) {
        char source[48] = "All mice";
        if (usb_controller_identity_valid(&menu->mouse_source)) {
            uint8_t slot = usb_controller_identity_resolve(&menu->mouse_source, 0U,
                                                           usb_hid_service_mouse_devices());
            usb_controller_device_t device;
            if (usb_controller_identity_get(slot, &device))
                (void)snprintf(source, sizeof(source), "USB %u %.32s", (unsigned)slot + 1U, device.name);
            else
                (void)snprintf(source, sizeof(source), "%04X:%04X (offline)",
                               (unsigned)menu->mouse_source.vendor_id, (unsigned)menu->mouse_source.product_id);
        }
        hgr_draw_value_item(fb, x, y + (CMUI_ROW_H + CMUI_ROW_GAP), w,
                            menu->item_focus == 1U, "Mouse source", source);
        hgr_draw_mouse_sensitivity_item(fb, x, y + 2 * (CMUI_ROW_H + CMUI_ROW_GAP),
                                        w, (uint8_t)(menu->item_focus == 2U),
                                        menu->mouse_sensitivity);
    } else if (menu->slot2_card == SLOT2_CARD_PHASOR) {
        hgr_draw_item(fb, x, y + (CMUI_ROW_H + CMUI_ROW_GAP), w,
                      (uint8_t)(menu->item_focus == 1U), "Phasor audio settings...", HGR_WHITE);
    } else {
        const uint8_t players = config_menu_slot2_player_count(menu->slot2_card);
        for (uint8_t player = 0U; player < players; ++player) {
            char label[16];
            (void)snprintf(label, sizeof(label), "Player %u", (unsigned)player + 1U);
            hgr_draw_value_item(fb, x,
                y + ((int)(player + 1U) * (CMUI_ROW_H + CMUI_ROW_GAP)), w,
                (uint8_t)(menu->item_focus == (uint32_t)player + 1U), label,
                config_menu_slot2_device_text(menu->slot2_player_devices[player]));
        }
    }
}

void config_menu_draw_ethernet(uint16_t *fb,
                               const config_menu_t *menu,
                               int x,
                               int y,
                               int w)
{
#ifdef APPLETINI_HTTP_SERVICE
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP - 1;
#else
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;
#endif
    char mac[18];
    char ip[16];
    char subnet[16];
    char gateway[16];
    char dns[16];
    char label[40];

    if (menu == NULL) {
        return;
    }

    hgr_draw_check_item(fb, x, y, w,
                        (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_SLOT),
                        menu->ethernet_slot1_enabled, "Enable in Slot 1");
    if (menu->ethernet_slot1_enabled == 0U) {
        return;
    }

    config_menu_format_mac(menu->ethernet_config.mac, mac, sizeof(mac));
    config_menu_format_ipv4(menu->ethernet_config.ip, ip, sizeof(ip));
    config_menu_format_ipv4(menu->ethernet_config.subnet, subnet, sizeof(subnet));
    config_menu_format_ipv4(menu->ethernet_config.gateway, gateway, sizeof(gateway));
    config_menu_format_ipv4(menu->ethernet_config.dns, dns, sizeof(dns));

    hgr_draw_check_item(fb, x, y + row_h, w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_ETHERNET_ITEM_CONFIG_ENABLED),
                        menu->ethernet_config_enabled,
                        "Configure network at boot");
    hgr_draw_value_item(fb, x, y + (2 * row_h), w,
                        (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_MODE),
                        "Address Mode",
                        config_menu_ethernet_address_mode_text(
                            menu->ethernet_address_mode));

    (void)snprintf(label,
                   sizeof(label),
                   "MAC [%u/6]",
                   (unsigned)config_menu_ethernet_selected_index(menu,
                                                                 UTHERNET2_MAC_LEN) +
                   1U);
    hgr_draw_value_item(fb, x, y + (3 * row_h), w,
                        (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_MAC),
                        label,
                        mac);

    (void)snprintf(label,
                   sizeof(label),
                   "IP [%u/4]",
                   (unsigned)config_menu_ethernet_selected_index(menu,
                                                                 UTHERNET2_IPV4_LEN) +
                   1U);
    hgr_draw_value_item(fb, x, y + (4 * row_h), w,
                        (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_IP),
                        label,
                        ip);

    (void)snprintf(label,
                   sizeof(label),
                   "Subnet [%u/4]",
                   (unsigned)config_menu_ethernet_selected_index(menu,
                                                                 UTHERNET2_IPV4_LEN) +
                   1U);
    hgr_draw_value_item(fb, x, y + (5 * row_h), w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_ETHERNET_ITEM_SUBNET),
                        label,
                        subnet);

    (void)snprintf(label,
                   sizeof(label),
                   "Gateway [%u/4]",
                   (unsigned)config_menu_ethernet_selected_index(menu,
                                                                 UTHERNET2_IPV4_LEN) +
                   1U);
    hgr_draw_value_item(fb, x, y + (6 * row_h), w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_ETHERNET_ITEM_GATEWAY),
                        label,
                        gateway);

    (void)snprintf(label, sizeof(label), "DNS [%u/4]",
        (unsigned)config_menu_ethernet_selected_index(menu, UTHERNET2_IPV4_LEN) + 1U);
    hgr_draw_value_item(fb, x, y + (7 * row_h), w,
        (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_DNS), label, dns);
    hgr_draw_item(fb, x, y + (8 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_READ),
                  "Read config from card",
                  HGR_WHITE);
    hgr_draw_item(fb, x, y + (9 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_WRITE),
                  "Write config to card",
                  HGR_WHITE);
    hgr_draw_item(fb, x, y + (10 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_DHCP),
                  "Get IP from network (DHCP)",
                  HGR_WHITE);
    hgr_draw_item(fb, x, y + (11 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_TEST),
                  "Test link",
                  HGR_WHITE);
    hgr_draw_item(fb, x, y + (12 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_FTP_SD),
                  menu->ethernet_ftp_sd_remote_active ?
                      "SD Card FTP Sharing [ACTIVE]" :
                      "SD Card FTP Sharing",
                  HGR_WHITE);
#ifdef APPLETINI_HTTP_SERVICE
    hgr_draw_item(fb, x, y + (13 * row_h), w,
                  (uint8_t)(menu->item_focus == CONFIG_ETHERNET_ITEM_COGS),
                  "CoGS games", HGR_WHITE);
#endif
}

void config_menu_draw_transwarp(uint16_t *fb,
                                const config_menu_t *menu,
                                int x,
                                int y,
                                int w)
{
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;
    const int option_gap = 8;
    const int option_w = (w - option_gap) / 2;
    const int option_x2 = x + option_w + option_gap;
    const int option_w2 = w - option_w - option_gap;
    const int slot_gap = 8;
    const int slot_w =
        (w - ((CONFIG_TRANSWARP_SLOT_COUNT - 1U) * slot_gap)) /
        CONFIG_TRANSWARP_SLOT_COUNT;
    uint8_t iigs;
    uint8_t onee_running;

    if (menu == NULL) {
        return;
    }

    if (menu->keyboard_page_active) {
        static const char * const labels[VTW_KEY_COUNT] = {
            "Open Apple", "Closed Apple", "Shift", "Caps Lock"
        };
        cmui_caption(fb, x + 18, y + 10, w - 36, "TransWarp Keyboard");
        for (unsigned i = 0U; i < VTW_KEY_COUNT; ++i) {
            const char *value = config_menu_usb_binding_source_text(
                USB_HID_MENU_SOURCE_KEY_BASE | menu->vtw_keys[i]);
            if (i == VTW_KEY_SHIFT && menu->vtw_keys[i] == 0xE1U &&
                menu->vtw_keys[VTW_KEY_OPEN] != 0xE5U &&
                menu->vtw_keys[VTW_KEY_CLOSED] != 0xE5U && menu->vtw_keys[VTW_KEY_CAPS] != 0xE5U)
                value = "Either Shift";
            if (menu->usb_binding_capture == CONFIG_MENU_USB_BIND_ACTION_COUNT + i)
                value = "Press a USB key";
            hgr_draw_value_item(fb, x, y + ((int)i + 1) * row_h, w,
                                menu->keyboard_focus == i, labels[i], value);
        }
        hgr_draw_item(fb, x, y + 5 * row_h, w, menu->keyboard_focus == VTW_KEY_COUNT,
                      "Restore defaults", HGR_WHITE);
        cmui_caption(fb, x + 18, y + 6 * row_h + 10, w - 36,
                     "Num Lock off    8  2  4  6 for arrows, decimal for Delete");
        cmui_caption(fb, x + 18, y + 7 * row_h + 10, w - 36,
                     "Num Lock on     Type numbers and the decimal point");
        return;
    }

    /* A physical GS uses its B1 boot handoff and a fixed 65816. */
    iigs =
        (boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS) ? 1U : 0U;
    onee_running =
        (menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) ? 1U : 0U;

    if (onee_running != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w,
                                   (uint8_t)(menu->item_focus ==
                                             CONFIG_TRANSWARP_ITEM_ENABLE),
                                   1U, "Accelerate the Apple II (ONE//e)");
    } else if (iigs != 0U && !boot_menu_service_gs_vtw_available()) {
        hgr_draw_check_item_dimmed(fb, x, y, w,
                                   (uint8_t)(menu->item_focus ==
                                             CONFIG_TRANSWARP_ITEM_ENABLE),
                                   menu->vtw_enabled, "IIgs acceleration requires B1");
    } else if (menu->usb_owned != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w,
                                   (uint8_t)(menu->item_focus ==
                                             CONFIG_TRANSWARP_ITEM_ENABLE),
                                   menu->vtw_enabled,
                                   iigs ? "Accelerate the Apple IIgs (BOOT mode)" :
                                          "Accelerate the Apple II (BOOT mode)");
    } else {
        hgr_draw_check_item(fb, x, y, w,
                            (uint8_t)(menu->item_focus ==
                                      CONFIG_TRANSWARP_ITEM_ENABLE),
                            menu->vtw_enabled,
                            iigs ? "Accelerate the Apple IIgs" : "Accelerate the Apple II");
    }
    if (iigs && !onee_running) {
        const uint32_t count = config_menu_gs_item_count(menu);
        const uint8_t local = menu->vtw_iigs_ram != GS_RAM_MOTHERBOARD;
        const char *size = menu->vtw_iigs_ram == GS_RAM_14MB ? "Appletini 14 MB" :
                           menu->vtw_iigs_ram == GS_RAM_8MB ? "Appletini 8 MB" : "Motherboard";
        const char *mirror = "Mirror video RAM to motherboard";
        const char *speed = vtw_gs_speeds[menu->vtw_iigs_speed].name;
        if (count > CONFIG_TRANSWARP_ITEM_GS_SPEED)
            hgr_draw_value_item(fb, x, y + row_h, option_w,
                                menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_SPEED, "Speed", speed);
        else
            hgr_draw_value_item_dimmed(fb, x, y + row_h, option_w, 0U, "Speed", speed);
        hgr_draw_value_item_dimmed(fb, option_x2, y + row_h, option_w2, 0U, "CPU", "65816");
        if (count > CONFIG_TRANSWARP_ITEM_GS_RAM)
            hgr_draw_value_item(fb, x, y + 2 * row_h, option_w,
                                menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_RAM, "Fast RAM", size);
        else
            hgr_draw_value_item_dimmed(fb, x, y + 2 * row_h, option_w, 0U, "Fast RAM", size);
        if (count > CONFIG_TRANSWARP_ITEM_GS_MIRROR)
            hgr_draw_check_item(fb, x, y + 3 * row_h, w,
                                menu->item_focus == CONFIG_TRANSWARP_ITEM_GS_MIRROR,
                                menu->vtw_iigs_video_mirror, mirror);
        else
            hgr_draw_check_item_dimmed(fb, x, y + 3 * row_h, w, 0U,
                                       !local || menu->vtw_iigs_video_mirror, mirror);
        return;
    }
    hgr_draw_value_item(fb, x, y + row_h, option_w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_SPEED),
                        "Speed:",
                        config_menu_vtw_speed_label(menu));
    hgr_draw_value_item(fb, option_x2, y + row_h, option_w2,
                        menu->item_focus == CONFIG_TRANSWARP_ITEM_CPU, "CPU",
                        vtw_cpu_name(vtw_cpu_effective(menu->vtw_cpu, onee_running, iigs)));
    hgr_draw_check_item(fb, x, y + (2 * row_h), option_w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_TURBO),
                        menu->vtw_turbo_enabled,
                        "Enable TURBO speed");
    hgr_draw_check_item(fb, option_x2, y + (2 * row_h), option_w2,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_SLUG),
                        menu->vtw_slug_key_enabled,
                        "Enable 0.05 MHz slug debug key");
    hgr_draw_check_item(fb, x, y + (3 * row_h), option_w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_IGNORE_C074),
                        menu->vtw_ignore_c074,
                        "Ignore $C074 Speed Switch");
    hgr_draw_check_item(fb, option_x2, y + (3 * row_h), option_w2,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_DISABLE_D2),
                        menu->vtw_disable_disk2_accel,
                        "Disable DiskII Acceleration");
    hgr_draw_item(fb, x, y + 8 * row_h, w,
                  menu->item_focus == CONFIG_TRANSWARP_ITEM_KEYBOARD,
                  "Keyboard", HGR_WHITE);
    /* Per-region slowdown (TransWarp DIP block 2): each enabled region
     * drops the core to 1 MHz for a window after it is touched, so
     * timing-sensitive I/O keeps working at high core speeds. */
    hgr_draw_check_item(fb, x, y + (4 * row_h), option_w,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_FLOATBUS),
                        (uint8_t)((menu->vtw_slowdown_mask & (1U << 7)) != 0U),
                        "Slow Floating bus ($C019,$C030-$C05F)");
    hgr_draw_check_item(fb, option_x2, y + (4 * row_h), option_w2,
                        (uint8_t)(menu->item_focus ==
                                  CONFIG_TRANSWARP_ITEM_PADDLE),
                        (uint8_t)((menu->vtw_slowdown_mask & (1U << 8)) != 0U),
                        "Slow Paddles/joystick ($C064-$C070)");
    cmui_caption(fb, x + 18, y + (5 * row_h) + 10, w - 36,
                 "Slow down physical slots:");
    for (uint8_t slot = 1U; slot <= CONFIG_TRANSWARP_SLOT_COUNT; ++slot) {
        const uint32_t item = CONFIG_TRANSWARP_ITEM_SLOT_FIRST + slot - 1U;
        const int slot_x = x + ((int)(slot - 1U) * (slot_w + slot_gap));
        const uint8_t phasor_auto_slow =
            config_menu_phasor_slot_enabled(menu, slot);
        const uint8_t checked =
            (uint8_t)(phasor_auto_slow != 0U ||
                      (menu->vtw_slowdown_mask &
                       (1U << (slot - 1U))) != 0U);
        char slot_label[4];

        (void)snprintf(slot_label, sizeof(slot_label), "%u", (unsigned)slot);
        if (phasor_auto_slow != 0U) {
            hgr_draw_check_item_dimmed(
                fb, slot_x, y + (6 * row_h), slot_w,
                (uint8_t)(menu->item_focus == item), checked, slot_label);
        } else {
            hgr_draw_check_item(
                fb, slot_x, y + (6 * row_h), slot_w,
                (uint8_t)(menu->item_focus == item), checked, slot_label);
        }
    }
    {
        char win_val[24];
        (void)snprintf(win_val, sizeof(win_val),
                       (menu->vtw_slowdown_cycles == 0U)
                           ? "%u cyc (disabled)" : "%u cyc",
                       (unsigned)menu->vtw_slowdown_cycles);
        hgr_draw_value_item(fb, x, y + (7 * row_h), option_w,
                            (uint8_t)(menu->item_focus ==
                                      CONFIG_TRANSWARP_ITEM_WINDOW),
                            "Slowdown window:", win_val);
    }
    /* A II/II+ has game-port buttons where the //e has its Apple keys, and
     * with no joystick they float and read pressed. vTW reads them as not
     * pressed unless this is checked. No other host has the fault, so the
     * row is dimmed there and before the boot ROM names the host. */
    if (onee_running == 0U &&
        boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIPLUS) {
        hgr_draw_check_item(fb, option_x2, y + (7 * row_h), option_w2,
                            (uint8_t)(menu->item_focus ==
                                      CONFIG_TRANSWARP_ITEM_IIPLUS_BUTTONS),
                            menu->vtw_iiplus_buttons,
                            "Use II+ joystick buttons");
    } else {
        hgr_draw_check_item_dimmed(fb, option_x2, y + (7 * row_h), option_w2,
                                   (uint8_t)(menu->item_focus ==
                                             CONFIG_TRANSWARP_ITEM_IIPLUS_BUTTONS),
                                   menu->vtw_iiplus_buttons,
                                   "Use II+ joystick buttons");
    }
}

void config_menu_draw_ram(uint16_t *fb,
                          const config_menu_t *menu,
                          int x,
                          int y,
                          int w)
{
    const int row_h = CMUI_ROW_H + CMUI_ROW_GAP;
    const uint8_t focused =
        (uint8_t)(menu != NULL && menu->item_focus == 0U);

    if (menu == NULL) {
        return;
    }

    const uint8_t physical_iigs =
        boot_menu_service_machine_mode() == CARD_MACHINE_MODE_IIGS &&
        menu->onee_mode_state != CONFIG_MENU_ONEE_MODE_RUNNING;

    if (physical_iigs != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w, focused,
                                   menu->ram_enabled, "Aux RAM / RamWorks blocked on IIgs");
    } else if (menu->usb_owned != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w, focused,
                                   menu->ram_enabled,
                                   "Provide 64K aux + 8MB RamWorks");
    } else if (boot_menu_service_aux_card_present() != 0U) {
        hgr_draw_check_item_dimmed(fb, x, y, w, focused,
                                   0U, "Physical AUX card supplies native AUX RAM");
    } else {
        hgr_draw_check_item(fb, x, y, w, focused,
                            menu->ram_enabled,
                            "Provide 64K aux + 8MB RamWorks");
    }
    hgr_draw_check_item(fb, x, y + row_h, w, (uint8_t)(menu->item_focus == 1U),
                        menu->ramworks_16mb, "RamWorks 16MB in place of 8MB");
    const char *private_label = "Private vTW RamWorks with physical AUX";
    if (menu->usb_owned || boot_menu_service_machine_mode() != CARD_MACHINE_MODE_IIE ||
        menu->onee_mode_state == CONFIG_MENU_ONEE_MODE_RUNNING) {
        hgr_draw_check_item_dimmed(fb, x, y + 2 * row_h, w, menu->item_focus == 2U,
                                   menu->vtw_private_ram, private_label);
    } else {
        hgr_draw_check_item(fb, x, y + 2 * row_h, w, menu->item_focus == 2U,
                            menu->vtw_private_ram, private_label);
    }
    if (menu->vtw_enabled && !physical_iigs) {
        const uint8_t expanded = boot_menu_service_aux_card_present()
            ? menu->vtw_private_ram : menu->ram_enabled;
        hgr_draw_item_dimmed(fb, x, y + 3 * row_h, w, 0U,
                             expanded ? "TransWarp on: 128K + RamWorks, accelerated"
                                      : "TransWarp on: 128K built in");
    }
}

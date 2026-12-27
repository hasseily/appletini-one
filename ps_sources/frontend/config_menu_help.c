/******************************************************************************
 * config_menu_help.c -- ALL config-menu help text, in one place.
 *
 * =====================  HOW TO EDIT THIS FILE  =============================
 *
 * The Help panel shows a block of lines that depends on which TAB you are on
 * and, optionally, which ITEM within that tab is highlighted.
 *
 *   - Every tab has a DEFAULT block (shown when no item override applies).
 *   - Any tab may add PER-ITEM overrides: when that item is highlighted, its
 *     block replaces the tab default.
 *
 * To change wording:  edit the strings in the relevant HELP(...) block below.
 * To add a line:      add another "..." string to the block.
 * To give one item its own help:
 *     1. Add a HELP(tabname_itemdesc, "line", "line", ...) block.
 *     2. Add an OVERRIDE(item_index, tabname_itemdesc) line to that tab's
 *        override list (create the list + the ", <list>" argument on the
 *        TAB row if it doesn't have one yet -- see USB for an example).
 *
 * Each display line is one entry. Lines are shown as written (no automatic
 * wrapping), so keep them roughly <= 100 characters to fit the panel. Use an
 * empty string "" for a blank spacer line.
 *
 * The Video and Clock tabs append live, runtime-computed
 * status lines after the text below; that happens in config_menu.c and is
 * intentionally NOT here, because those lines depend on current state.
 * =========================================================================
 ******************************************************************************/

#include "config_menu_help.h"
#include "config_menu_internal.h"   /* for config_tab_t / CONFIG_TAB_* */
#include "http_download.h"

/* --- authoring helpers: you should not need to change these --------------- */

#define HELP_COUNT(arr) ((uint32_t)(sizeof(arr) / sizeof((arr)[0])))

/* Declare a named block of help lines. */
#define HELP(name, ...) \
    static const char * const help_##name[] = { __VA_ARGS__ }

/* One per-item override row (inside a tab's override list). */
#define OVERRIDE(item_index, name) \
    { (uint32_t)(item_index), help_##name, HELP_COUNT(help_##name) }

/* A tab row with no per-item overrides. */
#define TAB(tab_id, name) \
    { (tab_id), help_##name, HELP_COUNT(help_##name), NULL, 0U }

/* A tab row that has a per-item override list. */
#define TAB_WITH_OVERRIDES(tab_id, name, ovr_list) \
    { (tab_id), help_##name, HELP_COUNT(help_##name), \
      (ovr_list), HELP_COUNT(ovr_list) }

typedef struct {
    uint32_t             item;
    const char * const  *lines;
    uint32_t             count;
} help_override_t;

typedef struct {
    uint32_t                tab;
    const char * const     *default_lines;
    uint32_t                default_count;
    const help_override_t  *overrides;
    uint32_t                override_count;
} help_tab_t;

/* ======================================================================== */
/*  PROFILES                                                                */
/* ======================================================================== */
HELP(profiles,
    "Profiles store complete menu configurations under 0:/PROFILES, including media paths and video choices.",
    "Choose a profile to load it, save the current working setup, rename it, or attach a PNG thumbnail.",
    "Take screenshots of the Apple display using the USB-owned menu; screenshots are saved to 0:/SCREENSHOTS");

HELP(profiles_choose,
    "Choose profile opens the carousel rooted at 0:/profiles.",
    "Use Left/Right to browse, Enter to open a folder or load a profile, and Back to move up or close.",
    "Loading a profile replaces the working configuration and immediately applies its saved settings.");

HELP(profiles_save_current,
    "Save to current profile writes the current menu configuration into the selected profile.",
    "It is available after Choose profile or Save As and overwrites that profile's saved settings.",
    "The profile name and thumbnail are left unchanged.");

HELP(profiles_save_as,
    "Save As creates a profile in the carousel's current folder from the working configuration.",
    "Enter a new name with the Apple keyboard in BOOT mode or the on-screen keyboard in USB mode.",
    "The new profile becomes current; use Set image separately if you want a thumbnail.");

HELP(profiles_rename,
    "Rename profile changes the selected profile's folder name without changing its settings or thumbnail.",
    "It is available only after a profile is selected. Existing or invalid names are rejected.");

HELP(profiles_set_image,
    "Set image selects a PNG for the current profile and stores it as a normalized 560x384 thumbnail.",
    "The source PNG is not changed. This action is available only after a profile is selected.");

static const help_override_t profiles_overrides[] = {
    OVERRIDE(0U, profiles_choose),
    OVERRIDE(1U, profiles_save_current),
    OVERRIDE(2U, profiles_save_as),
    OVERRIDE(3U, profiles_rename),
    OVERRIDE(4U, profiles_set_image),
};

/* ======================================================================== */
/*  BOOT SETTINGS                                                           */
/* ======================================================================== */
HELP(boot_settings,
    "The wait sets how long the 'A' prompt shows before boot.",
    "3 or 5 seconds boot after the wait. Unlimited waits for 'A' or Esc. Always show menu opens the menu now.",
    "Press 'A' at the prompt for BOOT mode; the Apple keyboard drives the menu.",
    "In normal use the USB device's MENU key opens USB mode, and the USB keys drive the menu.",
    "Leave the Apple keyboard alone in USB mode: it reaches the running program.",
    "In USB bindings, Up/Down move within a column, Left/Right move columns, and Enter captures a new input.",
    "ONE//e fixes Reset and the Apple keys. Pause/Break opens or closes its menu; either Windows key opens it.",
    "In the ONE//e menu, arrows move, Enter selects, Tab/Shift+Tab changes tabs, and Esc goes back.",
    "These menu keys override saved bindings only in ONE//e. With the menu closed, navigation keys type into the Apple.",
    "A long press of the saved mouse or gamepad OK binding can still open or close the menu.",
    "Speed keys step through presets or toggle the saved speed with 1 MHz on the //e or 2.8 MHz on the IIgs.");

HELP(boot_timeout,
    "How long the boot 'A' prompt shows before the machine boots on its own.",
    "3 or 5 seconds boot after the wait. Unlimited waits until you press 'A' (menu) or Esc (boot).",
    "Always show menu skips the prompt and opens this menu on every power-on.");

HELP(boot_device,
    "Which drive the Appletini boots from: the SmartPort drives or the Disk II drives.",
    "SmartPort boots the images on the SmartPort tab; Disk II boots the floppy images on the Disk II tab.",
    "Disk II boot requires Slot 6 to be on.",
    "Turning Slot 6 off also selects SmartPort as the boot device.");

HELP(boot_onee,
    "Runs the Appletini without the Apple //e, using the built-in 65c02 accelerator and a virtual",
    "motherboard. This mode is only available when there is no Apple bus activity detected.",
    "Any such activity disables this mode.",
    "Outside the Apple //e, the jumper supplies the 5V needed for standalone ONE//e or Multitini.",
    "For additional safety, only run the standalone mode when the card is out of the Apple.");

HELP(boot_onee_standard,
    "Chooses cadence for the built-in ONE//e only: NTSC has 262 lines and 130 fabric clocks per cycle.",
    "PAL has 312 lines and 131 fabric clocks per cycle. Both begin vertical blank at scanner line 192.",
    "Profiles save and restore this target. A live change stays pending until the next virtual reset or restart.",
    "This row appears only while ONE//e is active. A physical Apple's video standard remains automatic.");

HELP(boot_golden_updater,
    "Saves pending disk and settings writes, then reboots the card into the Golden SD updater.",
    "Golden checks the SD card for updates before it starts the chosen firmware.");

HELP(boot_startup_firmware,
    "Chooses Appletini or Multitini on the next power-on. The choice is saved in flash, outside profiles.",
    "A missing or corrupt firmware falls back to the other verified firmware. Both missing stays in golden.",
    "This needs the multiboot golden bootloader. Only a verified installed firmware can be selected.");

HELP(boot_switch_firmware,
    "Reboots the card into Multitini for this session. The saved startup firmware stays unchanged.",
    "Pending disk and settings writes are saved before reboot. Golden validates Multitini after reset.",
    "Finish screenshots, print jobs, and remote SD sharing first. A failed save cancels the switch.",
    "Inside the Apple //e, Multitini gets 5V from the host and needs no standalone jumper.",
    "The jumper supplies 5V only when the card is outside the Apple, for standalone ONE//e or Multitini.",
    "The Apple program will lose this card's services.");

HELP(boot_bind_reset,
    "Restores every USB menu binding below to its factory default.",
    "Bindings are editable only while the menu was opened from the Apple boot prompt ('A' + BOOT mode).");

HELP(boot_bind_nav,
    "Moves the menu selection: Up/Down within a column, Left/Right across columns.",
    "Press Enter on the row, then press the USB key or gamepad input you want to bind.");

HELP(boot_bind_tabs,
    "Cycles the menu tabs up or down. Unbound LB and RB also select the previous and next tab.",
    "Press Enter on the row, then press the USB key or gamepad input you want to bind.");

HELP(boot_bind_ok_back,
    "OK activates the selected item; BACK leaves a browser or closes the menu.",
    "Press Enter on the row, then press the USB key or gamepad input you want to bind.");

HELP(boot_bind_prtscr,
    "Screenshot keys, active at all times, not just in the menu.",
    "PRTSCR A2 crops the displayed Apple picture with its effects; OUTPUT SCREEN saves the whole output.",
    "Screenshots save to SD in the background. Keyboard keys and controller buttons can trigger them.");

HELP(boot_bind_tw_speed,
    "TransWarp speed keys, active at all times: toggle between full speed and 1 MHz,",
    "or step the speed preset up and down. They work only while the TransWarp is enabled.");

HELP(boot_bind_gs_speed,
    "GS 2.8MHz switches between 2.8 MHz and your saved speed. GS SPEED+ and GS SPEED- step",
    "from 1 MHz to TURBO. These keys work during acceleration and leave the saved speed alone.");

HELP(boot_bind_tw_slug,
    "Toggles the 0.05 MHz slug speed for debugging, active at all times.",
    "The key works only when the slug debug key is armed on the TransWarp tab.");

HELP(boot_reset_computer,
    "Computer reset sends Ctrl-Reset. The running program controls what happens next.",
    "You may lose unsaved work. Choose Right and press Return to confirm.");
HELP(boot_reboot_computer,
    "Computer reboot starts a fresh boot. On a IIgs, hold Open Apple through reset.",
    "You may lose unsaved work. Choose Right and press Return to confirm.");

/* Startup firmware is in flash, outside profiles. ONE//e shares its standard
 * row with the USB reset row. */
static const help_override_t boot_settings_overrides[] = {
    OVERRIDE(0,  boot_timeout),
    OVERRIDE(1,  boot_device),
    OVERRIDE(CONFIG_MENU_BOOT_RESET_COMPUTER_ITEM, boot_reset_computer),
    OVERRIDE(CONFIG_MENU_BOOT_REBOOT_COMPUTER_ITEM, boot_reboot_computer),
    OVERRIDE(CONFIG_MENU_BOOT_ONEE_ITEM, boot_onee),
    OVERRIDE(CONFIG_MENU_BOOT_GOLDEN_UPDATER_ITEM, boot_golden_updater),
    OVERRIDE(CONFIG_MENU_BOOT_STARTUP_FIRMWARE_ITEM, boot_startup_firmware),
    OVERRIDE(CONFIG_MENU_BOOT_SWITCH_FIRMWARE_ITEM, boot_switch_firmware),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_RESET_ITEM, boot_bind_reset),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 0U, boot_bind_nav),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 1U, boot_bind_nav),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 2U, boot_bind_nav),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 3U, boot_bind_nav),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 4U, boot_bind_tabs),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 5U, boot_bind_tabs),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 6U, boot_bind_ok_back),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 7U, boot_bind_ok_back),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 8U, boot_bind_prtscr),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 9U, boot_bind_prtscr),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 10U, boot_bind_tw_speed),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 11U, boot_bind_tw_speed),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 12U, boot_bind_tw_speed),
    OVERRIDE(CONFIG_MENU_BOOT_USB_BIND_FIRST_ITEM + 13U, boot_bind_tw_slug),
    OVERRIDE(CONFIG_MENU_BOOT_ONEE_STANDARD_HELP_ITEM, boot_onee_standard),
    OVERRIDE(CONFIG_MENU_BOOT_GS_SPEED_HELP_ITEM, boot_bind_gs_speed),
};

/* ======================================================================== */
/*  VIDEO   (config_menu.c appends a live "PAL Accurate" note)              */
/* ======================================================================== */
HELP(video,
    "Highlight a Video control for details. Changes apply immediately and persist in the active config.",
    "Legacy output, effects, borders, character ROM, bezel, and diagnostics are configured independently.",
    "Performance varies. At best, the Appletini ONE can run at about 125 FPS in full 1080p resolution.",
    "It dips below 60 FPS only with debug, a 1080p bezel, borders, and ghosting all enabled.",
    "Ghosting, a phosphor persistence effect across frames, is by far the most expensive feature.");

HELP(video_output,
    "Color renders legacy Apple video with the selected Color mode.",
    "Monochrome removes artifact color and uses the selected White, Green, or Amber tint.",
    "SHR ignores this switch and follows its own $C029 black-and-white control.");

HELP(video_variant,
    "Color selects a decoder; Monochrome selects White, Green, or Amber.",
    "Idealized and RGB keep crisp colors; Composite Monitor and TV model artifacts.",
    "TV modes keep their own color and horizontal response.",
    "Phosphor blur softens color and monochrome; Dot bleed applies only to mono.",
    "PAL Accurate models PAL timing; its colors use NTSC-derived tables.",
    "Neither PAL mode models a PAL chroma delay-line decoder.");

HELP(video_dot_bleed,
    "Dot bleed softens monochrome dot edges during the 2x horizontal expansion.",
    "Light and Medium brighten gap edges while keeping the middle of a four-column gap dark.",
    "Strong adds a little light at the gap center. Fine text has less contrast as bleed increases.",
    "It applies to Monochrome output and to Video-7 forced mono frames. SHR is not affected.");

HELP(video_video7,
    "Video-7 mono watches the $C05E/$C05F soft-switch sequence used by compatible Video-7 software.",
    "When enabled, a certain switch combination will force monochrome output.",
    "Disable it if you see software in monochrome when it should be in color.");

HELP(video_video7_mix,
    "COL140M is also the Video-7 mode called MIX. It mixes color and monochrome within one DHGR scanline.",
    "It is present in the Video-7 and Chat Mauve RGB cards. The most famous image in this mode is the",
    "elephant image. The Appletini demo disk has such an image as well.",
    "When enabled, Video-7 state 10 selects MIX through the $C05E/$C05F soft-switch sequence.",
    "The byte high bits select color or monochrome at each four-dot color boundary.");

HELP(video_scanlines,
    "Scanlines darken repeated output rows after enlargement.",
    "At 2x height, Light, Medium, and Strong keep 75%, 50%, and 25% of each dark row.",
    "At 4x, one, two, or three rows are black. At 1x, scanlines have no effect.");

HELP(video_pixel_mask,
    "Add a pixel texture to the Apple picture and its optional border.",
    "Aperture grille repeats RGB columns. Shadow mask staggers each row.",
    "LCD grid dims every third row or column. These masks keep a fixed pitch.",
    "Dot Mask uses 2x2 dots at 1x and rounded 4x4 dots at 2x.",
    "The decorative bezel, menus and status overlays stay unchanged.");

HELP(video_brightness,
    "Shift the light level of the Apple picture and its border.",
    "Left and Right adjust by 5% from -100% to 100%. Return restores 0%.",
    "Large shifts can hide detail in dark or bright areas.");

HELP(video_black_level,
    "Adjust shadows after gamma while keeping white fixed.",
    "Raise it to lighten black. Lower it to darken near-black colors.",
    "Left and Right adjust by 1% from -25% to 25%. Return restores 0%.");

HELP(video_contrast,
    "Adjust the difference between light and dark colors around middle gray.",
    "Left and Right adjust by 5% from 0% to 200%. Return restores 100%.");

HELP(video_gamma,
    "Adjust midtones while keeping black and white fixed.",
    "Above 1.00 lightens midtones. Below 1.00 darkens them.",
    "Left and Right adjust by 0.05 from 0.50 to 2.50. Return restores 1.00.");

HELP(video_ghosting,
    "Phosphor ghosting retains bright pixels from earlier displayed frames and decays them over time.",
    "Light, Medium, and Strong increase persistence, so motion and flashes leave longer trails.",
    "Ghosting is expensive, so avoid mixing it with borders, full screen bezels and debug.");

HELP(video_blur,
    "Blur spreads each Apple pixel into nearby pixels.",
    "Light softens rows. Medium also blends nearby lines. Strong widens the blur.",
    "Glow adds light; ghosting leaves a fading trail. Both work with blur.",
    "Blur and glow cost speed, especially with borders, bezels and debug.");

HELP(video_glow,
    "Phosphor glow adds light around bright pixels. Strength sets the added light.",
    "On the IIgs, turn on Blur to use Glow. Turning Blur off keeps your saved Glow strength.",
    "Larger size multipliers enlarge the halo with the picture.");

HELP(video_format_badge,
    "Show video mode labels the current Apple format (HGR, DHGR, SHR4, 3200...) in a corner.",
    "SHR submodes are read from the in-band SDD control bytes; legacy modes from the soft switches.",
    "Interlaced legacy variants report their base mode until legacy interlace support lands.");

HELP(video_border,
    "Enables the IIgs-style border. This is cycle accurate and has moderate performance impact.",
    "From BASIC, POKE 49204,N selects one of 16 colors; only the low nibble is used.");

HELP(video_border_color,
    "This is the power-on and Apple-reset value of the $C034 border latch.",
    "Changing it applies immediately. Software can override it via the $C034 soft switch.",
    "The override lasts until another menu color change or Apple reset restores this value.");

HELP(video_border_outside,
    "Bezel keeps the selected background outside the cycle-accurate border.",
    "Flood extends the border's frame-end color and CRT effects to the screen edges.",
    "Flood forces Show bezel and Show debugging Off and disables both controls in Flood mode.");

HELP(video_rom,
    "Select a 4096-byte or 8192-byte Apple //e character ROM from the SD card.",
    "An 8192-byte dual-charset dump uses its first 4096-byte bank; invalid files are rejected.",
    "Built-in uses the enhanced US //e ROM. This changes glyphs, not the Apple system ROM.");

HELP(video_show_bezel,
    "Show bezel paints the selected background around the Apple image; Off leaves a black surround.",
    "Visibility changes immediately and does not alter the Apple video signal or its memory.",
    "Border Flood forces this Off and disables it until Bezel mode is selected again.");

HELP(video_bezel,
    "Choose a PNG that matches the selected output resolution; it starts at the top left.",
    "The larger the image, the more the performance impact, but it remains moderate.",
    "Auto tries 0:/bezel.png, then 0:/bezels/bezel.png, then the embedded default.",
    "Show bezel controls visibility. Border Flood disables this file selector.");

HELP(video_debug,
    "Show debugging overlays live firmware, video, compositor, USB, and storage diagnostics.",
    "Use it to inspect frame rate, timing, and service state while diagnosing firmware or hardware.",
    "It adds overlay drawing. Border Flood forces it Off and disables this control.",
    "Debugging has a mild performance impact. Let us know if you want additional debug information.");

HELP(video_resolution,
    "Choose the display resolution. Changes apply immediately and are saved with the profile.",
    "Size multiplier sets the centered Apple picture size; Max uses the largest whole-number fit.",
    "Borders scale with the picture and get clipped at the screen edges.",
    "Supply a bezel PNG at the selected resolution. The display must support the chosen mode.");

HELP(video_size_multiplier,
    "Max uses the largest whole-number scale that fits. Choose 1x or 2x to set a fixed limit.",
    "The picture stays centered. Borders scale with it and get clipped at the screen edges.",
    "SHR may need a smaller scale: 1200x800 fits legacy at 2x and SHR at 1x.",
    "Your choice stays saved when SHR or a lower resolution needs a smaller scale.");

static const help_override_t video_overrides[] = {
    OVERRIDE(CONFIG_VIDEO_ITEM_RESOLUTION, video_resolution),
    OVERRIDE(CONFIG_VIDEO_ITEM_SIZE_MULTIPLIER, video_size_multiplier),
    OVERRIDE(CONFIG_VIDEO_ITEM_OUTPUT, video_output),
    OVERRIDE(CONFIG_VIDEO_ITEM_VARIANT, video_variant),
    OVERRIDE(CONFIG_VIDEO_ITEM_ROM, video_rom),
    OVERRIDE(CONFIG_VIDEO_ITEM_VIDEO7, video_video7),
    OVERRIDE(CONFIG_VIDEO_ITEM_COL140M, video_video7_mix),
    OVERRIDE(CONFIG_VIDEO_ITEM_SCANLINES, video_scanlines),
    OVERRIDE(CONFIG_VIDEO_ITEM_PIXEL_MASK, video_pixel_mask),
    OVERRIDE(CONFIG_VIDEO_ITEM_DOT_BLEED, video_dot_bleed),
    OVERRIDE(CONFIG_VIDEO_ITEM_BLUR, video_blur),
    OVERRIDE(CONFIG_VIDEO_ITEM_GLOW, video_glow),
    OVERRIDE(CONFIG_VIDEO_ITEM_GHOSTING, video_ghosting),
    OVERRIDE(CONFIG_VIDEO_ITEM_BRIGHTNESS, video_brightness),
    OVERRIDE(CONFIG_VIDEO_ITEM_BLACK_LEVEL, video_black_level),
    OVERRIDE(CONFIG_VIDEO_ITEM_CONTRAST, video_contrast),
    OVERRIDE(CONFIG_VIDEO_ITEM_GAMMA, video_gamma),
    OVERRIDE(CONFIG_VIDEO_ITEM_BORDER, video_border),
    OVERRIDE(CONFIG_VIDEO_ITEM_BORDER_COLOR, video_border_color),
    OVERRIDE(CONFIG_VIDEO_ITEM_BORDER_FLOOD, video_border_outside),
    OVERRIDE(CONFIG_VIDEO_ITEM_SHOW_BEZEL, video_show_bezel),
    OVERRIDE(CONFIG_VIDEO_ITEM_BEZEL, video_bezel),
    OVERRIDE(CONFIG_VIDEO_ITEM_DEBUG, video_debug),
    OVERRIDE(CONFIG_VIDEO_ITEM_BADGE, video_format_badge),
};

/* ======================================================================== */
/*  SMARTPORT                                                               */
/* ======================================================================== */
HELP(smartport,
    "SmartPort presents up to eight block devices as ProDOS/SOS-style mass-storage units.",
    "Each SP row selects, replaces, or clears an image on the SD card; duplicate images are blocked.",
    "Supported: HDV, 2MG, 2IMG, and PO images of any size.",
    "Light-brown TXT files open in a reader. UP/DOWN scroll, LEFT/RIGHT turn pages, ESC returns.",
    "SuperSprite shares slot 7; when it is enabled, the rest of this page is disabled.");

HELP(smartport_supersprite,
    "SuperSprite: a TMS9918 VDP plus AY-3-8910 (3-voice PSG) sound card. It renders sprites and tile",
    "graphics as an overlay on the Apple video and adds PSG sound.",
    "It lives in SLOT 7, which is the SmartPort slot -- enabling it disables the SmartPort disk rows",
    "and RAM32 until you turn SuperSprite off again.",
    "To use it: boot first (Disk II or SmartPort), then enable SuperSprite to run the VDP Software.",
    "Turn it back off to restore SmartPort. Changes apply immediately.");

HELP(smartport_ram32,
    "RAM32 is a volatile 32MB SmartPort block device backed by Appletini RAM.",
    "It appears as an additional SmartPort disk and is useful as a fast scratch disk.",
    "Turning it off keeps its contents in RAM. A reboot or power loss clears them.",
    "It is independent of RamWorks-style Apple II memory in the RAM tab.");

static const help_override_t smartport_overrides[] = {
    OVERRIDE(SMARTPORT_DEVICE_COUNT + 1U, smartport_ram32),
    OVERRIDE(SMARTPORT_DEVICE_COUNT + 2U, smartport_supersprite),
};

/* ======================================================================== */
/*  DISK II                                                                 */
/* ======================================================================== */
HELP(disk2,
    "Disk II emulates slot 6 drives with activity overlay and optional drive-door and activity audio.",
    "Select Disk 1 or Disk 2 to attach or clear an image; write-protected files show a lock.",
    "Supported: WOZ, NIB, DSK, DO, PO, 2MG, and 2IMG (16-sector only).",
    "Light-brown TXT files open in a reader. UP/DOWN scroll, LEFT/RIGHT turn pages, ESC returns.");

/* ======================================================================== */
/*  SLOT 2                                                                  */
/* ======================================================================== */
HELP(mouse,
    "Choose Mouse, 4Play, SNES MAX, Phasor, or Off. Changes apply immediately.",
    "Mouse source defaults to All mice. Choose a USB mouse or a keyboard's trackpad to use it alone.",
    "The card remembers the mouse. Reconnect a mouse without a USB serial number to the same port.",
    "Mouse sensitivity changes movement speed.",
    "4Play supports four players with directions and fire buttons. SNES MAX supports two full gamepads.",
    "For each player, Auto picks an available controller; USB 1-8 selects a device; Off leaves it empty.",
    "SNES buttons follow their positions: B bottom, Y left, A right, X top; shoulders are L and R.");

/* ======================================================================== */
/*  MOCKINGBOARD / PHASOR                                                   */
/* ======================================================================== */
HELP(phasor,
    "Phasor sound card: four YM2149 chips, 12 channels, and two SSI-263 speech chips.",
    "The Phasor is essentially 2 Mockingboard cards in one slot. It should run all Mockingboard software.",
    "Use Left/Right or Enter on the first row to select Off, Slot 4, or Slot 2.",
    "On a ROM 1 IIgs, select Slot 2 to leave slot 4 internal for the native mouse.",
    "Pan sliders position the AY channels and each SSI. SSI volume sets speech level against the AYs.",
    "Bass, Mid, Treble, and Volume adjust the complete mix.");

HELP(phasor_mockingboard_only,
    "Locks the card in plain Mockingboard mode and ignores Phasor $C0nX mode-switch writes.",
    "Only AY0 and AY1 remain active, providing the six channels of a standard Mockingboard.",
    "Both speech chips remain active (when used by software).",
    "Use this when software misdetects a Phasor or behaves incorrectly in native or Echo+ mode.");

HELP(phasor_volume_envelope,
    "Chooses the PSG output-level curve used for fixed-volume and hardware-envelope playback.",
    "Original AY-3-8913 uses the classic 16-level response; YM-2149 has a finer 32-level curve.",
    "This changes loudness steps and timbre, not the envelope shape, period, or timing.");

HELP(phasor_bass,
    "Adjusts low-frequency content in the complete Phasor mix, including PSG and speech audio.",
    "Range is -8 to +8; 0 adds no bass adjustment. Negative values cut and positive values boost.",
    "Strong boosts can clip loud passages, so balance Bass against the Volume control.",
    "TIP: Increase bass substantially, as 8-bit software tends to lack low-end presence."
);

HELP(phasor_mid,
    "Adjusts middle-frequency content in the complete Phasor mix, including PSG and speech audio.",
    "Range is -8 to +8; 0 adds no mid adjustment. Negative values cut and positive values boost.",
    "Cut for a softer sound or boost for more presence; strong boosts can clip loud passages.");

HELP(phasor_treble,
    "Adjusts high-frequency content in the complete Phasor mix, including PSG and speech audio.",
    "Range is -8 to +8; 0 adds no treble adjustment. Negative values cut and positive values boost.",
    "Cut to soften hiss and sharp edges, or boost for clarity; strong boosts can clip.");

HELP(phasor_volume,
    "Adjusts overall gain after PSG panning, speech mixing, and the Bass, Mid, and Treble controls.",
    "Range is -8 to +8; 0 adds no gain. Negative values reduce level and positive values raise it.",
    "Positive gain can saturate the 16-bit output; reduce it if loud passages sound distorted.");

HELP(phasor_ssi_volume,
    "Adjusts both SSI speech chips against the AY channels, from -5 dB to +5 dB in 1 dB steps.",
    "The default is 0 dB, which adds no mixer gain. Enter selects 0 dB.",
    "This adjusts the mix without changing speech timing, pitch, or the chip's amplitude register.");

HELP(phasor_ssi_pan,
    "Positions one SSI speech chip between the left and right outputs: 0 is left and 15 is right.",
    "SSI0 defaults to left and SSI1 defaults to right. Enter selects the near-center position, 8.",
    "Each chip stays active in Mockingboard Only mode when software uses it.");

static const help_override_t phasor_overrides[] = {
    OVERRIDE(PHASOR_MOCKINGBOARD_ONLY_FOCUS, phasor_mockingboard_only),
    OVERRIDE(PHASOR_AUDIO_FOCUS_BASE + PHASOR_AUDIO_CONTROL_BASS, phasor_bass),
    OVERRIDE(PHASOR_AUDIO_FOCUS_BASE + PHASOR_AUDIO_CONTROL_MID, phasor_mid),
    OVERRIDE(PHASOR_AUDIO_FOCUS_BASE + PHASOR_AUDIO_CONTROL_TREBLE, phasor_treble),
    OVERRIDE(PHASOR_AUDIO_FOCUS_BASE + PHASOR_AUDIO_CONTROL_VOLUME, phasor_volume),
    OVERRIDE(PHASOR_PSG_MODE_FOCUS, phasor_volume_envelope),
    OVERRIDE(PHASOR_SSI_VOLUME_FOCUS, phasor_ssi_volume),
    OVERRIDE(PHASOR_SSI_PAN_FOCUS_BASE, phasor_ssi_pan),
    OVERRIDE(PHASOR_SSI_PAN_FOCUS_BASE + 1U, phasor_ssi_pan),
};

/* ======================================================================== */
/*  ETHERNET                                                                */
/* ======================================================================== */
HELP(ethernet,
    "Ethernet enables the slot 1 Uthernet II-compatible W5100S interface.",
    "When disabled, all network configuration and actions are hidden and DHCP cannot run.",
    "Enable the card to expose its address, saved configuration, DHCP, and link-test controls.");

HELP(ethernet_config,
    "When Enable in Slot 1 is on, configure at boot writes static fields or runs DHCP according to",
    "Address Mode. DHCP runs in the background after startup and negotiates a fresh lease instead of",
    "replaying the old address. It may take up to 20s for DHCP to complete, so be patient before testing",
    "network software after a boot. It is always faster to use a static address.");

HELP(ethernet_fields,
    "Enter moves to the next byte or octet; Left/Right decrements or increments the selected value.",
    "MAC is saved as six hexadecimal bytes; IP, subnet, gateway, and DNS use dotted decimal.");

HELP(ethernet_dhcp,
    "DHCP uses the configured MAC address to request IP, subnet, gateway, and DNS from the network.",
    "A successful lease enables boot configuration; later boots request a fresh lease.");

HELP(ethernet_test,
    "Test link reads the W5100S identity/version, PHY link status, and current IP from the card.");

HELP(ethernet_ftp_sd,
    "Starts anonymous read/write FTP access to the SD card on TCP port 21.",
    "Only clients in the configured local subnet can connect; active FTP mode is not supported.",
    "FTP owns Ethernet and the SD card until Enter, Escape, Back, or Menu stops sharing.",
    "Use this only on a trusted LAN: FTP sends file data without encryption.");

#ifdef APPLETINI_HTTP_SERVICE
HELP(ethernet_cogs,
    "Browse Apple II games from the CoGS catalog over Ethernet.",
    "Select an 8-bit game or Replay collection to save it to " HTTP_DOWNLOAD_COGS_DIRECTORY " on the SD card.");
#endif

static const help_override_t ethernet_overrides[] = {
    OVERRIDE(CONFIG_ETHERNET_ITEM_CONFIG_ENABLED, ethernet_config),
    OVERRIDE(CONFIG_ETHERNET_ITEM_MAC, ethernet_fields),
    OVERRIDE(CONFIG_ETHERNET_ITEM_IP, ethernet_fields),
    OVERRIDE(CONFIG_ETHERNET_ITEM_SUBNET, ethernet_fields),
    OVERRIDE(CONFIG_ETHERNET_ITEM_GATEWAY, ethernet_fields),
    OVERRIDE(CONFIG_ETHERNET_ITEM_DNS, ethernet_fields),
    OVERRIDE(CONFIG_ETHERNET_ITEM_DHCP, ethernet_dhcp),
    OVERRIDE(CONFIG_ETHERNET_ITEM_TEST, ethernet_test),
    OVERRIDE(CONFIG_ETHERNET_ITEM_FTP_SD, ethernet_ftp_sd),
#ifdef APPLETINI_HTTP_SERVICE
    OVERRIDE(CONFIG_ETHERNET_ITEM_COGS, ethernet_cogs),
#endif
};

/* ======================================================================== */
/*  SLOT 5 PROCESSOR                                                        */
/* ======================================================================== */
HELP(applicard,
    "Choose one virtual processor card for slot 5. The Z80 option is PCPI Appli-Card compatible",
    "with 2 MB of banked RAM. The ALF option emulates a fully expanded 640 KB AD8088 Plus",
    "and its shared Apple-memory window. Physical slot 5 must be empty.");

HELP(applicard_processor,
    "Z80 Appli-Card runs PCPI CP/M with the firmware's built-in boot ROM.",
    "ALF AD8088 Plus provides an 8088 and 640 KB RAM, including the AD128K-compatible range.",
    "PC Transporter provides a V30 guest CPU with a hard disk file. Floppy drives are not supported.",
    "Changing the selection resets the selected virtual processor. Turn acceleration off",
    "while using AD8088 because both processors need to master the Apple bus.");

HELP(applicard_resource,
    "Resource usage sets how much Appletini CPU time the selected processor may claim per pass.",
    "Maximum gives the PC Transporter longer CPU bursts during foreground work.",
    "It can speed up calculations and games that spend most of their time on the CPU.",
    "Standard gives menus and other services more time between bursts.");

static const help_override_t applicard_overrides[] = {
    OVERRIDE(1, applicard_processor),
    OVERRIDE(2, applicard_resource),
};

/* ======================================================================== */
/*  TRANSWARP                                                               */
/* ======================================================================== */

HELP(transwarp,
    "A virtual TransWarp accelerator. Never use with a physical accelerator installed.",
    "When accelerating, the machine becomes an Enhanced //e with the full 128K. RamWorks can also",
    "be enabled for an additional 8MB that runs at accelerator speed.",
    "Turn acceleration on or off from BOOT mode only (press 'A' during boot); the speed",
    "preset can be changed at any time, even mid-session. Boot settings can bind USB keys",
    "for live speed control: 1 MHz toggle, speed up/down, and the 0.05 MHz slug toggle.");

HELP(transwarp_cpu,
    "Select 65C02 or 65816. Restart TransWarp or cold reboot ONE//e to apply.",
    "On the Apple IIgs this setting is fixed to 65816.");

HELP(transwarp_speed,
    "Each CPU saves its own speed. The 65816 defaults to 2.8 MHz (IIgs). Its 7 MHz setting",
    "matches the TransWarp GS rating. Memory and bus waits can lower the effective speed.",
    "1 MHz cycle-exact locks every core cycle to the Apple bus clock and passes cycle-counting",
    "speed detectors and vapor lock, but disable acceleration for really precise demos.",
    "Most I/O and video writes always run at 1 MHz bus speed, whatever the setting.");

HELP(transwarp_turbo,
    "TURBO is a special ultrafast mode for software that does not need exact 65C02 cycle timing.",
    "This speed setting, unlike the others, does not guarantee an exact speed. It will fluctuate",
    "depending on the running software, due to instruction and data caching. You can expect",
    "anywhere between 60MHz and 110MHz effective speed, with an average around 75MHz.");

HELP(transwarp_ignore_c074,
    "$C074 is the TransWarp software speed switch: $00 selects fast, $01 selects 1 MHz,",
    "and $03 disables acceleration until reset. When checked, vTW ignores every write to",
    "$C074 and keeps the speed chosen here or by USB. This can break copy protection, disk",
    "access, sound, serial I/O, and other code that uses $C074 to protect timed operations.");

HELP(transwarp_keyboard,
    "Use a USB keyboard or keypad on a physical II, II+ or //e with TransWarp running.",
    "Press Return and then a USB key to bind it. Esc cancels. A key in use swaps places.",
    "Num Lock starts off. For a keypad, try / and * for the Apple keys, - for Shift and + for Caps Lock.",
    "The II+ starts with Caps Lock on. Toggle it to type lowercase on the Apple keyboard.");

HELP(transwarp_iiplus_buttons,
    "For a II or II+ host only. Where the //e has its Apple keys, a II+ has game port buttons,",
    "and with no joystick plugged in they read as pressed. vTW runs //e software, so it reads",
    "them as not pressed. Check this box if a joystick is plugged into the II+ and you want its",
    "buttons. USB controller buttons work either way.");

HELP(transwarp_disable_disk2_accel,
    "Disables vTW's private fast-read path for the virtual Disk II card. Every Disk II access",
    "then uses the original physical 1 MHz path. Use this if a WOZ or copy-protected disk",
    "fails with Disk II acceleration. Reads will be slower; writes already use the 1 MHz path.");

HELP(transwarp_slug,
    "Arms the 0.05 MHz 'slug' USB speed key for extremely slow debugging. Off by default:",
    "the slug key is ignored until armed here, so an accidental press mid-session can't drop",
    "the machine to a near-halt without warning. When armed, the bound slug key toggles 0.05 MHz",
    "against the configured speed, and a notice appears at the top of the screen on each toggle.",
    "Disarming this while slugged immediately restores the configured speed. The setting persists.");

HELP(transwarp_slowdown_floatbus,
    "Slows the CPU to 1 MHz after floating-bus/video I/O in $C030-$C05F or VBL status $C019.",
    "This covers the speaker, undriven motherboard I/O, graphics switches and annunciators.",
    "Use it for correct speaker pitch and software that cycle-counts against the video scanner.",
    "Floating-bus read data is always emulated; this option controls only the slowdown window.");

HELP(transwarp_slowdown_paddle,
    "Slows the CPU to 1 MHz for a short window after getting paddle or joystick input.",
    "The slowdown window is the same as the other slowdown regions.");

HELP(transwarp_slowdown_slots,
    "Enable slowdown for the slots where you have physical cards that are sensitive to timings or",
    "cycle-counting detection. This includes disk controllers, mouse cards, music cards and other",
    "peripherals that expect the Apple bus to run at 1 MHz.",
    "Per-slot slowdown mirrors the real TransWarp's DIP block 2: after the core touches an enabled",
    "timing-sensitive region, it drops to 1 MHz for the slowdown window, then resumes full speed.",
    "The slot with the virtual Phasor slows to 1 MHz, unless the slowdown window is 0.");

HELP(transwarp_slowdown_window,
    "Controls the duration of the slowdown window for all slowdown regions.",
    "The window is how long (in cycles) each touch stays at 1 MHz. As a rule, the faster the acceleration,",
    "the longer the window, but it depends on the software; pick 16k, 32k, or the maximum 65535 cycles when",
    "a very fast core needs to stay locked through longer stretches, like a beam-synced effect",
    "or a long device loop. Pick the shortest window that works for your software.",
    "A window of 0 disables the slowdown for all regions, also for the slot of the virtual Phasor.");

HELP(transwarp_gs,
    "B1 can run the IIgs from the Appletini 65816. Choose Fast RAM before leaving the boot menu.",
    "Turn acceleration off to use the motherboard CPU and its installed memory.");

HELP(transwarp_gs_ram,
    "Left and Right select 8 MB or 14 MB of Appletini RAM for the next boot. The default is 8 MB.",
    "The 14 MB setting reserves the last 64 KB so GS/OS can allocate full banks.",
    "Turn acceleration off for physical DMA cards that need access to IIgs RAM.");

HELP(transwarp_gs_mirror,
    "Keep this on for the IIgs video outputs. Turn it off to update only the Appletini display.",
    "With mirroring off, the IIgs monitor can show stale pixels. Video switches still work.",
    "This choice applies at the next accelerated boot with Appletini RAM.");

HELP(transwarp_gs_speed,
    "Left and Right change and save the speed. The IIgs starts at 2.8 MHz by default.",
    "Set temporary speed keys in Boot Settings. TURBO runs without a speed cap.",
    "Software can still select 1 MHz. Motherboard access and disk timing can slow the CPU.");

static const help_override_t transwarp_overrides[] = {
    OVERRIDE(CONFIG_TRANSWARP_GS_SPEED_HELP, transwarp_gs_speed),
    OVERRIDE(CONFIG_TRANSWARP_GS_ENABLE_HELP, transwarp_gs),
    OVERRIDE(CONFIG_TRANSWARP_GS_RAM_HELP, transwarp_gs_ram),
    OVERRIDE(CONFIG_TRANSWARP_GS_MIRROR_HELP, transwarp_gs_mirror),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SPEED, transwarp_speed),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_CPU, transwarp_cpu),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_TURBO, transwarp_turbo),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLUG, transwarp_slug),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_IGNORE_C074, transwarp_ignore_c074),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_DISABLE_D2, transwarp_disable_disk2_accel),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_FLOATBUS, transwarp_slowdown_floatbus),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_PADDLE, transwarp_slowdown_paddle),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 1U, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 2U, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 3U, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 4U, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_FIRST + 5U, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_SLOT_LAST, transwarp_slowdown_slots),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_WINDOW, transwarp_slowdown_window),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_KEYBOARD, transwarp_keyboard),
    OVERRIDE(CONFIG_TRANSWARP_ITEM_IIPLUS_BUTTONS, transwarp_iiplus_buttons),
};

/* ======================================================================== */
/*  CLOCK   (config_menu.c inserts a live link-state line)                  */
/* ======================================================================== */
HELP(clock,
    "Clock exposes the PCF8563 real-time clock as a \"no-slot\" clock for Apple software.",
    "The fields load the hardware time when the tab opens; \"Read RTC\" reloads them, \"Write RTC\" stores edits.",
    "The clock is battery-backed and keeps time when the Appletini ONE is powered off.",
    "Check the CR2032 coin battery voltage regularly, and replace it when it drops below 2.5V.");

/* ======================================================================== */
/*  RAM                                                                     */
/* ======================================================================== */
HELP(ram,
    "Memory the Appletini provides to the Apple IIe. Change it from BOOT mode before software runs.",
    "SmartPort uses logical slot 7. On a IIgs set slot 7 to Your Card.",
    "For native video use slot 3 on ROM 0/1 or slots 1-6 on ROM 3.");

HELP(ram_provide,
    "Appletini serves 64K auxiliary memory plus a RamWorks III compatible 8MB expansion.",
    "Change this only from BOOT mode (press 'A' during boot);",
    "The boot ROM probes the aux slot at every boot: if a physical extended 80-column card is found,",
    "the motherboard CPU keeps using that card for AUX RAM.",
    "With TransWarp acceleration on, 128K is built into the accelerator and the 8MB RamWorks",
    "is served from PSRAM at accelerator speed. With physical AUX, use the private vTW option.");

HELP(ram_16mb,
    "Gives the RamWorks expansion 255 banks (16MB) in place of 128 banks (8MB).",
    "Change this from BOOT mode, or at any time in ONE//e mode (then restart the Apple).",
    "Leave it off if a program fails to find its memory:",
    "some programs accept bank numbers up to 127 only.");

HELP(ram_private,
    "Adds the selected RamWorks size while TransWarp runs on a //e with an AUX card.",
    "Bank zero keeps its usual video writes. Higher banks live in Appletini RAM.",
    "The motherboard CPU keeps its own AUX card when TransWarp stops.");

static const help_override_t ram_overrides[] = {
    OVERRIDE(0, ram_provide),
    OVERRIDE(1, ram_16mb),
    OVERRIDE(2, ram_private),
};

/* ======================================================================== */
/*  USB                                                                     */
/* ======================================================================== */
HELP(usb,
    "USB controls USB0 device modes and USB1 joysticks, paddles, keyboards, and mice.",
    "USB joysticks and paddles work with TransWarp on II, II+ or //e and in standalone ONE//e.",
    "By default USB0 is detached. SuperDuperDisplay is persistent; SD Card Remote Mounting is a modal",
    "maintenance mode that should be exited after ejecting the disk on the host.");

HELP(usb_sdd,
    "SDD stream sends every Apple bus cycle over USB0 to SuperDuperDisplay running on a PC, which",
    "regenerates video and audio there. SDD is open source software on GitHub.",
    "SD Card Remote Mounting is not available while SDD is active.");

HELP(usb_sd_remote,
    "SD Card Remote Mounting exposes the card's SD filesystem to the host over USB0.",
    "This is modal because desktop operating systems issue heavy command bursts. Appletini services",
    "only the bridge and exit controls until you eject on the host and leave this mode.",
    "Software running on the slot 5 processor pauses during the mount and resumes when you exit.",
    "SD Card Remote Mounting is not available while SDD is active.");

HELP(usb_joystick,
    "USB joysticks and paddles work with TransWarp on II, II+ or //e.",
    "They also work in standalone ONE//e mode.",
    "Open these settings to choose the controls, adjust their response, and test them.");

HELP(joystick_paddle,
    "Choose Paddle 1 to Paddle 4, then choose its USB input and axis. Settings save with profiles.",
    "Up/Down selects a row; Left/Right or Enter changes it. Esc/Back returns to USB.",
    "Move your controller to test. Use keys or buttons to navigate.");

HELP(joystick_device,
    "Each Apple paddle can use a different USB input. Auto uses the first connected gamepad.",
    "Choosing a connected input saves that device, so it can return on a different USB input number.",
    "Mouse and keypad axes need an explicit input choice. Check the raw values as you move them.",
    "A missing saved device keeps its paddle centred until that device connects.");

HELP(joystick_source,
    "Choose X, Y, Z, RX, RY, RZ, Slider, Dial, Wheel, or Pan from the selected USB input.",
    "Auto uses X/Y for paddles 1/2 and RX/RY (or Z/RZ) for paddles 3/4.",
    "Relative controls return to centre between steps. Off keeps this paddle centred.");

HELP(joystick_invert,
    "Turn this on if movement goes the wrong way.");

HELP(joystick_sensitivity,
    "Higher values make the same movement have a larger effect.",
    "Values below 100% also limit the maximum paddle value, even at full travel.");

HELP(joystick_deadzone,
    "Ignore small movements near the centre. Increase this if the game moves when you let go.",
    "For paddles, start at 0%.");

HELP(joystick_defaults,
    "Reset all four paddles to Auto device and axis, normal direction, 100% sensitivity, and 0% deadzone.");

HELP(joystick_back,
    "Return to the USB tab. Changes apply as you make them.");

static const config_menu_help_block_t joystick_help[] = {
    { help_joystick_paddle, HELP_COUNT(help_joystick_paddle) },
    { help_joystick_device, HELP_COUNT(help_joystick_device) },
    { help_joystick_source, HELP_COUNT(help_joystick_source) },
    { help_joystick_invert, HELP_COUNT(help_joystick_invert) },
    { help_joystick_sensitivity, HELP_COUNT(help_joystick_sensitivity) },
    { help_joystick_deadzone, HELP_COUNT(help_joystick_deadzone) },
    { help_joystick_defaults, HELP_COUNT(help_joystick_defaults) },
    { help_joystick_back, HELP_COUNT(help_joystick_back) },
};

config_menu_help_block_t config_menu_help_resolve_joystick(uint32_t item)
{
    return joystick_help[item < HELP_COUNT(joystick_help) ? item : 0U];
}

static const help_override_t usb_overrides[] = {
    OVERRIDE(0, usb_sd_remote),
    OVERRIDE(1, usb_sdd),
    OVERRIDE(CONFIG_USB_ITEM_JOYSTICK, usb_joystick),
};

/* ======================================================================== */
/*  PRINTING                                                                */
/* ======================================================================== */
HELP(printing,
    "The virtual Super Serial Card prints as an ImageWriter II. It shares slot 1 with the",
    "Uthernet II. Print from the Apple with PR#1 (or select an SSC in slot 1 in your software).",
    "Each printed page becomes a PNG file in 0:/printouts on the SD card.");

HELP(printing_browse,
    "Browse the saved printouts with a preview. ENTER opens actions for the selected printout.",
    "Choose Rename, or choose Delete and confirm it. SPACE remains a direct Delete shortcut.",
    "A print job closes a few seconds after the",
    "Apple stops sending data; the last partial page is saved at that point.");

static const help_override_t printing_overrides[] = {
    OVERRIDE(1, printing_browse),
};

/* ======================================================================== */
/*  ABOUT                                                                   */
/* ======================================================================== */
HELP(about,
    "The firmware is open-source and available on GitHub. We only stand on the shoulders of giants.",
    "Rikkles && KKR75 - Yarze, Lebanon");

/* ======================================================================== */
/*  MASTER TABLE -- one row per tab.                                        */
/*  Use TAB(...) for a plain tab, TAB_WITH_OVERRIDES(...) if it has         */
/*  per-item help. The order here does not matter; lookup is by tab id.     */
/* ======================================================================== */
static const help_tab_t k_help_tabs[] = {
    TAB_WITH_OVERRIDES(CONFIG_TAB_PROFILES, profiles, profiles_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_BOOT_SETTINGS, boot_settings,
                       boot_settings_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_VIDEO, video, video_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_SMARTPORT, smartport, smartport_overrides),
    TAB(CONFIG_TAB_DISK2,         disk2),
    TAB(CONFIG_TAB_MOUSE,         mouse),
    TAB_WITH_OVERRIDES(CONFIG_TAB_MOCKINGBOARD, phasor, phasor_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_ETHERNET, ethernet, ethernet_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_APPLICARD, applicard, applicard_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_TRANSWARP, transwarp, transwarp_overrides),
    TAB(CONFIG_TAB_CLOCK,         clock),
    TAB_WITH_OVERRIDES(CONFIG_TAB_RAM, ram, ram_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_USB, usb, usb_overrides),
    TAB_WITH_OVERRIDES(CONFIG_TAB_PRINTING, printing, printing_overrides),
    TAB(CONFIG_TAB_ABOUT,         about),
};

/* ------------------------------------------------------------------------ */

config_menu_help_block_t config_menu_help_resolve(uint32_t tab, uint32_t item)
{
    config_menu_help_block_t block = { NULL, 0U };

    for (uint32_t t = 0U; t < HELP_COUNT(k_help_tabs); ++t) {
        const help_tab_t *entry = &k_help_tabs[t];

        if (entry->tab != tab) {
            continue;
        }

        /* Per-item override wins over the tab default. */
        for (uint32_t o = 0U; o < entry->override_count; ++o) {
            if (entry->overrides[o].item == item) {
                block.lines = entry->overrides[o].lines;
                block.count = entry->overrides[o].count;
                return block;
            }
        }

        block.lines = entry->default_lines;
        block.count = entry->default_count;
        return block;
    }

    return block;
}

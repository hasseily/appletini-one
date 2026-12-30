# USB1 host startup

USB1 serves keyboards, mice, HID axis devices and wired Xbox 360/Xbox One
controllers, including devices behind a USB hub. USB0 has a separate device-side role.

## Startup and connector power

The Zynq EHCI controller and the USB3300 PHY both need host setup. Starting
EHCI and setting its port-power bit alone does not establish the PHY's
VBUS drive and detection state. The frontend now programs and reads back
the USB3300 registers, then enables connector power after EHCI is running.
It checks the PHY's VBUS-valid indication before reporting startup success.

The Appletini ONE board routes USB3300 CPEN to the TPS25221 power switch.
Its EXTVBUS input connects to the switch's open-drain FAULT# signal without
a pull-up. The host uses the PHY's internal VBUS comparator. The startup
settings are Function Control `0x41`, Interface Control `0x10`, and OTG
Control `0x66` after power-on. ULPI access and VBUS waits have time limits;
a failed check returns an error instead of reporting a working host.

On stop or failed startup, the frontend clears the VBUS drive bits before
suspending the PHY. If power-off cannot be verified, it keeps the PHY
accessible and reports the failure. Shutdown waits once for up to 100 ms.
If VBUS stays high, the host stays stopped. A later `usb1 start` or menu
refresh checks power-off again before it starts the host.

The setup follows the same-board fix in
[Multitini commit c2b87fa](https://github.com/hasseily/multitini-one/commit/c2b87fad2913580de296eb9b06a9186b57deeefa).
See also the [Microchip USB3300 data sheet, sections 6.5.3 and 6.5.4](https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/00001783C.pdf).
The adapted source retains its GPL-3.0-only notice.

## Mouse motion

The ARM sends signed 17-bit X and Y deltas and sets bit 8 of the commit
word at `$40050010`. Apple position writes take effect on Y-high. Clamp
writes take effect on the clamp command. When either coincides with USB
motion, the FPGA applies the delta once after the Apple change. A button
report alone leaves both coordinates untouched. READMOUSE samples both
coordinates and status at X-low and consumes that sample at `$C0AD`.

## UART evidence

A successful PHY startup prints:

```text
[usb1] ULPI 0424:0004 host VBUS valid func=41 iface=10 otg=66
```

That confirms power setup, not device enumeration. A connected hub or HID
device should then produce connection, reset, and configuration events.
`ev=12` is only `USBH_EVENT_INIT`; `settled during prompt, 1 events` by
itself does not show that any device was found.

Use `usb1 status` over the control UART to inspect the service, root port,
and cached PHY results. Reading status does not enumerate devices or run
new ULPI transactions. The cache records startup/shutdown checks; PORTSC
reports the current controller state.

## Stalled USB host at the Apple prompt

On a //e running F1.4.0dev41 with a 2109:2822 hub, USB1 reported valid
power but no active HID interfaces. The host had stopped (USBCMD
`00010B30`, USBSTS `000CD498`). The log showed repeated descriptor
failures. After a USB restart the driver reached the 045e:028e Xbox 360
controller, reported a busy control transfer and stopped answering the
UART. JTAG showed CPU0 scanning the asynchronous list. It had reached
two interrupt transfers that pointed at each other, Xbox input and LED
output. The Apple had requested the menu and CPU0 had acknowledged it
(`05052025`), but the frontend had closed the display.

Native tests reproduce a way to mix those two lists. If a transfer
finishes on the last poll, the old wait could time out with its completion
still pending. The next request could then free a queue head while the
controller still owned it. The capture shows the broken lists but does
not identify the first missed completion.

The host consumes completions before checking the deadline, clears old
signals on reuse and checks for a finished transfer before freeing its
queue head. It limits list walks and tries one USB1 restart after a halt
or a broken schedule. A second fault stops USB1 until a manual refresh.
Ordinary device errors and an empty port do not trigger a restart.
The frontend also checks for a new ROM menu request after Apple RESET
and limits the extra USB settling wait to five seconds at the next poll.

## Binding keyboard media keys and controls

In the Apple boot menu, open **Boot Settings**, select an action under
**USB Menu Bindings**, then press the key or turn the dial. Playback,
volume, brightness, browser, application-launch and system keys can drive
the same actions as letter keys. Turn a volume dial in each direction to
bind its two directions separately. A key that reports a held state can
also serve as the long-press menu control when assigned to **OK**.

Common controls have names such as **Play/Pause** and **Volume +**.
Other controls show their HID page and usage in hex. Appletini saves these
bindings in the configuration, including vendor buttons that the keyboard
describes as inputs. A keyboard that handles Fn internally must send a USB
event for Fn itself to be bindable. Its Fn combinations can still send
their own media or function keys.

Host tests replay reports for two captured keyboard descriptors. They cover
media keys on a separate interface, a keyboard sharing report IDs with a
mouse, and system and vendor buttons. A separate dial test covers repeated
turns and changes in absolute brightness. The usage names follow the
[USB-IF HID Usage Tables](https://www.usb.org/hid).

## USB keypad with TransWarp

Use ONE+ (B1) on the Apple II+. The //e supports both ONE (A3) and ONE+.
Plug a USB HID keypad into USB1. With TransWarp
running, the Apple keyboard and keypad work together. Open **TransWarp >
Keyboard**, pick a function, press Return or USB OK, then press the USB key.
Esc cancels. If another function uses that key, the two swap keys. Settings
and profiles save all four bindings. **Restore defaults** resets them.

| Function | Default USB key | Suggested keypad key |
| --- | --- | --- |
| Open Apple | Left Alt | / |
| Closed Apple | Right Alt | * |
| Shift | Either Shift | - |
| Caps Lock | Caps Lock | + |

Hold an Apple key or Shift while typing on the Apple keyboard. On a II+,
Caps Lock starts on. Toggle it for lowercase. Shift reverses the case of
letters. The card sees the characters the II+ keyboard sends, so USB Shift
cannot change the punctuation layout of the physical keyboard.

**Num Lock starts off** in physical TransWarp sessions. Keypad 8, 2, 4 and
6 send Up, Down, Left and Right. Decimal sends Delete. Press Num Lock for
digits and the decimal point. Dedicated arrows work in both modes. Choose
a keypad that sends the standard Num Lock key to the host.

The menu keeps its mouse and navigation bindings. Closing the menu returns
the keypad to the Apple. Keep the four keys clear of the menu open shortcut,
screenshots and speed shortcuts. The Apple keys add to the joystick buttons
and leave the physical paddles available.

### Num Lock and Caps Lock lights

Appletini sends the active Apple session's lock state to each compatible
USB keyboard and keypad. This includes keys you remap in **TransWarp >
Keyboard**. Plugging in a second keyboard or reconnecting a keypad updates
its lights without changing the Apple session.

| Session | Num Lock at startup | Caps Lock at startup |
| --- | --- | --- |
| TransWarp on II+ | Off | On |
| TransWarp on //e | Off | Off |
| Standalone ONE//e | On | Off |

Firmware uses the boot keyboard LED byte or the output report IDs and
bit positions from the device's HID descriptor. It skips reports that also
control unrelated device functions. A keypad that handles Num Lock locally
or ignores host output may show a different state.

To check a device, run `usb1 status` on the control UART. Each supported
output report has a `keyboard LEDs` line. The `sent` state means the USB
transfer completed. The device gives no feedback about the light itself.
A stall or three failed transfers disable that report until reconnection.
Input continues while the USB host waits for a reply.

## Reset or reboot from Boot Settings

Choose an action in the row below **Boot menu**. Press Right to select
**Yes**, then press Return or USB OK. Both actions can lose unsaved work.

- **Computer reset** sends Ctrl-Reset. It keeps the storage mapping and
  lets the running software handle the reset.
- **Computer reboot** starts a fresh boot like Ctrl-Open Apple-Reset.
  Appletini uses the boot device and prompt settings you selected.

On a physical **IIgs**, select **Yes** for **Computer reboot**, then
**hold Open Apple on the IIgs keyboard** as you press Return. Keep it
down through reset. Without the key the IIgs handles a plain reset.
Both choices stop a running IIgs TransWarp guest and reset the motherboard.
Use Reboot to start again after running with Appletini RAM.

Both commands also work on an identified II+ or //e with TransWarp on
or off. Standalone ONE//e uses its private reset controls. Neither
command needs a USB keypad.

Host tests cover key mapping, lock changes, LED packets, saved profiles
and reset commands. They replay the captured boot keyboard and composite
keyboard descriptors and simulate transport failures. FPGA simulation
covers keyboard strobes, joystick input and native II+ reboot on A3 and
B1. Physical keypad, LED and reset checks remain pending. The keypad and
reset features need both the new FPGA design and the ARM frontend.

## Standalone ONE//e keyboard controls

Standalone ONE//e starts with Num Lock on. The same keypad arrow and
Delete mappings apply when you turn it off. ONE//e keeps its fixed
keyboard shortcuts.

- **Ctrl+Delete**: warm reset, like Apple Control-Reset.
- **Ctrl+Alt+Delete**: cold reboot, like Apple Control-OpenApple-Reset.

Both shortcuts use forward Delete and apply only to standalone ONE//e.

ONE//e also provides fixed keyboard menu controls:

| Key | Action |
| --- | --- |
| Pause/Break | Open or close the menu |
| Left or right Windows/GUI | Open the menu |
| Arrow keys | Navigate while the menu is open |
| Enter or keypad Enter | Select while the menu is open |
| Tab / Shift+Tab | Next / previous tab while the menu is open |
| Esc | Go back while the menu is open |

Both Shift keys work with Tab. Fixed menu keys take precedence over saved
USB bindings in ONE//e. With the menu closed, arrows, Enter, Tab and Esc
keep their normal Apple input; only Pause/Break and Windows/GUI act as
keyboard menu shortcuts. Holding a saved keyboard OK key does not open or
close the ONE//e menu. Mouse and gamepad OK holds still work.

Left Alt remains Open Apple and right Alt remains Closed Apple. These changes
affect the ARM frontend only. Host tests cover key routing and menu actions;
physical USB-keyboard testing remains pending.

## ONE//e video standard in profiles

Profiles save and restore the ONE//e PAL/NTSC setting. Saving the current
profile or using Save As records the selected standard. Loading a profile
also saves that standard in the working configuration for the next boot.
Older profiles without this setting use NTSC; save them again after choosing
PAL if needed. Loading a profile keeps the standalone enable setting.

While ONE//e is running, a changed standard takes effect at the next virtual
reset or restart. The Boot Settings row shows when the change is pending.

## Names in the config menu

A USB keyboard can type profile names in **Save As** and **Rename**, and
rename printouts. These editors use the US keyboard layout, including Shift,
Caps Lock and keypad characters. Enter saves, Backspace deletes, and Esc
cancels. Saved keyboard shortcuts do not run while a name editor has focus.

Press **Y / Triangle** on a gamepad to show or hide the on-screen keyboard.
Use the D-pad to move and A / Cross to select a key. USB typing works with
the grid shown or hidden. The bottom bar shows the controls for the current
editor. Outside these editors, Y keeps its normal saved binding.

## ONE//e standby screen

A stopped card with a valid, quiet safety guard shows the Appletini logo and
an instruction to enable ONE//e in Boot Settings. Pause/Break or either
Windows key opens the menu with the ONE//e switch focused. The same fixed
arrows, Enter, Tab/Shift+Tab and Esc work in this menu while ONE//e is OFF.
Opening the menu does not turn the mode on or save an ON choice.

Standby uses a separate UI-only input flag. It does not assert the ONE//e
request, grant bus access or change the saved-ON restore and safety-stop
rules. Active Apple-bus signals, a missing guard, a pending restore, vTW
startup and firmware switching suppress standby. An open menu takes display
priority. This is a quiet-card setup hint, not proof that the card is unplugged.

CPU0 draws into the existing RGB565 output slots and shares the menu's decoded
logo cache. Each slot keeps the static screen until a menu, status, output-mode
or screenshot-overlay change needs a redraw. A failed logo decode falls back
to text. Native tests cover all six output sizes and state/input transitions;
physical display and keyboard testing remains pending.

## Validation

For USB joystick input, axis mapping, and paddle timing, see
[USB joysticks and paddles](README_USB_JOYSTICK.md).

```text
python scripts/test_usb1_phy_startup.py
python scripts/test_usb_ehci_completion.py
python scripts/test_golden_boot_policy.py
python scripts/test_usb_hid_service.py
python scripts/test_usb_gamepad_input.py
python scripts/test_usb_controller_identity.py
python scripts/test_usb_xbox_360.py
python scripts/test_cherryusb_time.py
python scripts/test_boot_menu_usb_keybindings.py
python scripts/test_onee_usb_controls.py
python scripts/test_onee_input_service.py
python scripts/test_profile_usb_text.py
python scripts/test_vtw_usb_joystick.py
python scripts/test_vtw_boot_start.py
python scripts/test_boot_menu_reset.py
python scripts/test_vtw.py
python scripts/test_onee_standby.py
```

The PHY regression runs the actual controller glue against a simulated
register interface, including stale warm-start state and injected failures.
It checks power/IRQ order, bounded waits, shutdown, and USB0 isolation.

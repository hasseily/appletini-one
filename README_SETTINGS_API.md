# Appletini settings service v2

We support the original ONE (A3) only on the Apple //e. ONE+ (B1) supports
the Apple II, II+, Europlus, //e and IIgs. The settings service works on
each supported host. Standalone ONE//e uses the //e settings.
The API works independently of Apple II DeskTop, which needs 128 KB
and double hi-res graphics.

Use standard SmartPort at `$C70D`, controller unit 0, selector `$89`.
On a IIgs, set slot 7 to **Your Card**. The GS/OS CDev calls the ROM
through FWEntry. Before sending a private command, check the slot 7
SmartPort signature and STATUS code 3 for `Appletini SP` at offset 9.
Use a 512-byte buffer and pad the three-parameter list to nine bytes.
The existing FPGA and slot ROM support the service. The ARM firmware
must support the current host. A GS-only v2 build returns result 3 and
no settings on other machines. Check READ before enabling controls.

## Using the service

1. Send STATUS (command `$00`, code `$89`) into a 512-byte buffer. Check
   carry, the X/Y byte count, the `ACFG` signature and version 2. Wait for
   a pending request to finish. Choose a fresh nonzero ID.
2. Send CONTROL (command `$04`, code `$89`) with a READ or SET request.
   A clear carry means the controller queued it. Only the outer ARM loop
   may apply an edit or save settings. A SmartPort checkpoint during a
   save can answer STATUS without entering the backend again.
3. Poll STATUS with a bound. Check the ID every time. Wait for ready, read
   the result and message, then collect the snapshot. A refusal can still
   return current settings. If an ID changes or a request times out, read
   again before deciding whether to send another edit.
4. For each further part, send SELECT with the same ID and the next byte
   offset. STATUS repeats the selected bytes until SELECT or a new request.
   Check the offset, total length and returned count at every step.

## CONTROL

All words use little-endian byte order. The standard two-byte SmartPort
payload length precedes the payload and excludes itself. The first four
payload bytes hold version 2, operation, ID low and ID high.

| Operation | Extra bytes | Effect |
| --- | --- | --- |
| 1 READ | None | Take a fresh snapshot. |
| 2 SET | ASCII `key=value` | Validate and apply one change. |
| 3 SELECT | Offset word | Set the cursor within a ready reply, up to and including its end. |
| 4 KEEP | Preview ID word | Commit the active, applied display mode. |
| 5 REVERT | Preview ID word | Cancel the display preview. |

Each key and value must contain 1 to 47 printable ASCII characters without
spaces, line endings, NUL or extra equals signs. Use the exact key spelling
and canonical values in the snapshot. Value comparison ignores ASCII case.
SELECT reuses the current request ID. Every other operation needs a new ID.
SmartPort errors include `$21` for an unsupported version or operation,
`$22` for malformed data, a stale ID or an invalid offset, and `$70` for busy.

## STATUS

Idle and busy replies contain only the 128-byte header. A ready reply adds
up to 384 bytes of text. Ignore reserved bytes. Check that X + 256 * Y equals
128 plus the part length.

| Byte offset | Size | Meaning |
| --- | --- | --- |
| 0 | 4 | ASCII `ACFG` |
| 4 | 1 | Protocol version 2 |
| 5 | 1 | Result |
| 6 | 2 | Configuration format version |
| 8 | 2 | Total text length, at most 4096 bytes |
| 10 | 2 | Selected byte offset |
| 12 | 2 | Part length |
| 14 | 1 | Message length, at most 62 bytes |
| 15 | 1 | 0 idle, 1 busy, 2 ready |
| 16 | 16 | Short firmware version, zero padded |
| 32 | 64 | Message field, use the length at 14 |
| 96 | 2 | Request ID |
| 98 | 1 | IIgs running speed preset or `$FF` if inactive, unknown or on another host |
| 99 | 1 | IIgs `$C02D` slot mask, bit n set for slot n set to Your Card |
| 100 | 1 | Bit 0 validates the slot mask |
| 102 | 2 | Active preview ID or zero |
| 128 | 0 to 384 | Slice of the snapshot |

| Result | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Unknown key |
| 2 | Invalid value |
| 3 | Locked, unavailable, or stale preview |
| 4 | Applied in memory. Save failed or the card deferred it. |
| 5 | Close the Appletini menu before editing. |
| 6 | Failure or expired preview. Read the current settings again. |
| 7 | Resolution preview. Send KEEP within 15 seconds to save it. |

## What can change

The snapshot contains LF-terminated `key=value` lines. Treat absent keys
as unavailable. The ARM allowlist excludes disk paths, network addresses,
bindings, SuperSprite and other settings that could interrupt the service.
The IIgs has up to 63 keys (12 read-only). Other hosts have up to 69
(13 read-only). The card keeps accelerator enable, slot assignments,
processors, RAM size, the SmartPort RAM disk and network setup read-only.
It checks player availability, Disk II boot eligibility and USB streaming
conflicts before applying an edit.

A border color fill locks the bezel and debug overlay only when the border
is enabled. Turn the border off or select the bezel background to edit them.

- `video.glow` keeps its saved strength when `video.blur` is OFF. The IIgs
  disables the effect and locks Glow edits until Blur is on again.
- `mouse.sensitivity` sets the speed of the Appletini USB MouseCard.
  The service omits this key and locks edits unless slot 2 exposes the
  MouseCard and a selected USB pointer is connected. The IIgs manages
  its own ADB mouse independently.
- `vtw.iigs.speed` selects a saved preset. The live preset at offset 98
  can differ after a keyboard override. Indices 0 through 7 mean TURBO, 1,
  2.8, 7, 14, 28, 33 and 44.4 MHz. The register reports a selected speed,
  not measured throughput. Speed takes effect immediately if accelerated.
- `vtw.iigs.video_mirror` accepts ON or OFF. The FPGA samples the video
  setting at the next accelerator takeover. Changing it preserves the
  running divider. If acceleration is off, both edits apply next time.
- `video.resolution` starts a trial. The SET snapshot shows the candidate.
  The saved mode stays intact until KEEP. Use the original preview ID in
  the body of KEEP or REVERT, with a fresh request ID in the header. Wait
  for the display to switch before confirming. Opening the card menu,
  resetting, failing the mode change or reaching the deadline ends the
  trial. Other SET requests must wait. Read again after cancellation.

### Apple II, II+, //e and standalone ONE//e

These machines omit the three `vtw.iigs.*` keys. They support these controls
in addition to the shared settings. Glow works independently of Blur.

| Key | Values |
| --- | --- |
| `video.output` | `COLOR`, `MONOCHROME` |
| `video.mono.color` | `WHITE`, `GREEN`, `AMBER` |
| `video.color.mode` | `COMPOSITE_MONITOR`, `IDEALIZED`, `RGB`, `COLOR_TV`. Only 50 Hz video accepts `PAL_ACCURATE_COMPOSITE` and `PAL_ACCURATE_TV`. |
| `video.video7.monochrome`, `video.dhgr.col140m` | `OFF`, `ON` |
| `video.dot.bleed` | `OFF`, `LIGHT`, `MEDIUM`, `STRONG` |
| `vtw.cpu` | `65C02` or `65816` for the saved preset, read-only |
| `vtw.turbo.enabled` | `OFF` or `ON`, read-only. Enable Turbo in the card menu before selecting preset 7. |
| `vtw.speed` | Saved preset 0 through 7. A custom divider reads as `CUSTOM`. |

Preset numbers follow the selected CPU's speed menu. In order, the 65C02
uses 1, 2.6, 3.6, 7, 13, 26, 33 MHz and TURBO. The 65816 uses 1, 2.8, 7,
14, 28, 33, 44.4 MHz and TURBO. One SET updates both mode and divider
for that CPU. If it runs now, the command also clears a keyboard override.
ONE//e reports `vtw.enabled=ON` and leaves the physical host's choice intact.

## Source and checks

- `ps_sources/frontend/smartport_service.c` routes STATUS and CONTROL and
  clears pending work on reset. `settings_api.c` owns requests and trials.
- `main.c` polls the queue and applies display previews. `config_menu.c`
  filters the file text, stages a copy, checks the value after parsing it,
  applies the edit and saves through the menu. `boot_menu_service.c` edits
  only the divider or video bit, preserving the other control fields.
- Run `python scripts/test_settings_api.py`, `python scripts/test_smartport_service.py`
  and `python scripts/test_smartport_rom.py` for the protocol, host selection,
  SmartPort dispatch and ROM checks. The menu test uses mock I/O and storage.
- On a II, II+, //e or ONE//e, read the settings, change the monochrome
  tint and select a speed. Check the card menu and restart to check the save.
- On a IIgs, check that RAM and enable remain dim. Change speed, override it
  with a key and toggle mirroring. The running preset should stay at the key
  override. Restart into acceleration to check mirroring. Try a resolution
  without Keep, wait 15 seconds, then confirm a second trial and check the
  saved mode after restart.

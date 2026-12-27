#ifndef VTW_SERVICE_H
#define VTW_SERVICE_H

/* Virtual TransWarp service (CPU0).
 *
 * The PL owns the CPU,
 * shadow memory, and bus engine. This service sequences the session --
 * waiting for a positive legacy-host identification, taking the bus, loading
 * the fixed Enhanced //e ROM into the shadow, then releasing the core -- and
 * exposes configuration plus `vtw status` diagnostics.
 *
 * Disabling the session releases /DMA at a PHI1 boundary, but the frozen
 * motherboard 6502 resumes from stale context: the user must CTRL-RESET,
 * exactly like the real TransWarp's off-until-reset semantics. */

#include <stdint.h>
#include "vtw_cpu.h"

void vtw_service_init(uint32_t uart_base);

/* Configuration intent (persisted by the config menu). The session engages
 * only once the boot ROM has positively identified a //e. */
void vtw_service_set_enabled(uint8_t enable);
uint8_t vtw_service_is_enabled(void);

/* Call once with the restored settings, before CPU0_READY releases initial
 * Apple RESET. A saved ON holds only the physical IIe ROM after its identity
 * report, so the first prompt/menu and storage boot run on vTW. ONE//e entry
 * clears this hold before releasing its private core. */
void vtw_service_prepare_boot_start(void);
/* Pulse RESET. A cold boot clears the II+/IIe warm vector. On the IIgs,
 * hold Open Apple on the host keyboard to request a cold boot. */
uint8_t vtw_service_reset_host(uint8_t cold);
/* The IIgs reset timer expires after about 31 ms. On success the caller
 * must park the board immediately, before stopping either ARM core.
 * If supplied, command_sent distinguishes a refusal from a failed STOP or HOLD. */
uint8_t vtw_service_hold_iigs_reset(uint8_t *command_sent);
/* CPU0 gives this cold-start transition priority over USB and storage. */
uint8_t vtw_service_boot_start_pending(void);
/* One live speed-apply attempt should precede the first storage service poll.
 * Failure leaves the working 1 MHz session and permits normal service work. */
uint8_t vtw_service_boot_handoff_pending(void);

/* speed_mode: CARD_CTRL_VTW_SPEED_*; pace_divider: fabric clocks per core
 * cycle in divided mode (min 2 = full rate; 37 ~= 3.6 MHz-equivalent).
 * TURBO requests fall back to MAX unless TURBO is enabled. An explicit
 * selection clears a live USB override, even for the same saved preset. */
void vtw_service_set_speed(uint8_t speed_mode, uint8_t pace_divider);
/* Reapply saved settings, preserving a live override when they are unchanged. */
void vtw_service_configure_speed(vtw_cpu_t cpu, uint8_t speed_mode,
                                 uint8_t pace_divider, uint8_t force);
uint8_t vtw_service_speed_mode(void);
uint8_t vtw_service_pace_divider(void);

/* TURBO opt-in (default off). Disabling changes configured and override
 * TURBO speeds to MAX, so later USB toggles cannot restore TURBO. */
void vtw_service_set_turbo_enabled(uint8_t enable);
uint8_t vtw_service_turbo_enabled(void);

/* Ignore all software writes to $C074, including fast, 1 MHz, and disable.
 * Enabling it live clears any value that software latched earlier. */
void vtw_service_set_ignore_c074(uint8_t ignore);

/* II/II+ host: read the real game-port buttons at $C061-$C063 under vTW.
 * Off (the default) reads them as not pressed, because they float high
 * with no joystick. Other hosts ignore the setting. Applies live. */
void vtw_service_set_iiplus_buttons(uint8_t use_real);

/* Force virtual Disk II accesses through the original physical 1 MHz path. */
void vtw_service_set_disk2_accel_disabled(uint8_t disable);
/* Fused fetch of the TURBO core, for tests. Not saved. */
void vtw_service_set_fuse_disabled(uint8_t disable);
void vtw_service_set_cpu(vtw_cpu_t cpu);
uint8_t vtw_service_fuse_disabled(void);

/* Apply the current effective Slot 6 service setting. */
void vtw_service_set_disk2_config_enabled(uint8_t enable);

/* Per-region slowdown (TransWarp DIP block 2): region_mask bits are
 * CARD_CTRL_VTW_SLOWDOWN_* (slots 1-7, floating-bus/video timing, paddle);
 * cycles is the 1 MHz window per region access (0 disables). */
void vtw_service_set_slowdown(uint16_t region_mask, uint16_t cycles);

/* Runtime speed overrides (USB keymap actions; $C074-style, never
 * persisted, cleared by a configured speed change or session stop). A live
 * host-vTW or ONE//e core changes at once. Without an active session, keys
 * report TW: OFF and leave the speed unchanged, whether the menu is open
 * or closed. A live override remains in force across a warm reset or a
 * recoverable private-runtime restart in that session. */
void vtw_service_speed_toggle(void);
void vtw_service_speed_step(int8_t dir);
void vtw_service_slug_toggle(void);
/* Slug key arming (TransWarp tab, default off). Disarming while slug
 * is active restores the configured speed. */
void vtw_service_set_slug_enabled(uint8_t enable);
/* One-line result of the last speed action, for the display overlay. */
const char *vtw_service_last_action_text(void);

/* 1 while the vTW owns the Apple bus (session active past takeover). */
uint8_t vtw_service_session_active(void);

/* ONE//e stand-alone entry. This path never changes the persisted host-vTW
 * intent or options and never waits for host identity, /DMA ownership,
 * physical RESET, or slot-7 handoff. start() requires the ONE//e supervisor
 * to report an effective, isolated session. disk2_enabled is the current
 * effective Slot 6 service state. */
uint8_t vtw_service_onee_start(uint8_t disk2_enabled);
/* Pause at a completed virtual CPU cycle without reset, ROM reload, or a
 * change to the selected speed. Used while the Appletini menu owns input. */
uint8_t vtw_service_onee_set_paused(uint8_t paused);
uint8_t vtw_service_onee_paused(void);
/* Start an ordered cold reboot of the running private machine. The service
 * holds virtual RES# while it invalidates the Enhanced //e warm-start
 * signature, then releases the same session with its live speed and pause
 * state intact. Returns zero without touching a host or unsafe session. */
uint8_t vtw_service_onee_cold_reboot(void);
/* Stop a failed private runtime so the same manual ONE//e session can retry.
 * This keeps its live speed override. */
void vtw_service_onee_suspend(void);
/* End the manual ONE//e session and clear all session-only overrides. */
void vtw_service_onee_stop(void);
uint8_t vtw_service_onee_running(void);

void vtw_service_poll(void);
void vtw_service_uart_status(uint32_t uart_base);
void vtw_service_uart_gs_disk_status(uint32_t uart_base);

/* Hex-dump `len` bytes of the shadow (18-bit physical space: $00000 main,
 * $10000 aux, $20000 ROM copy at $C000-based offsets) over the UART.
 * Reads via shadow port B; safe while the core runs. */
void vtw_service_uart_dump(uint32_t uart_base, uint32_t phys, uint32_t len);

#endif /* VTW_SERVICE_H */

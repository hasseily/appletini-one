#!/usr/bin/env python3
"""Execute native IIgs capture-state and renderer helpers on the host."""

import sys
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from test_joystick_config_menu import function
from test_onee_input_service import find_native_c_compiler

FRONT = Path(__file__).resolve().parents[1] / "ps_sources/frontend"


def main():
    renderer = (FRONT / "apple_cycle_renderer.c").read_text(encoding="utf-8")
    egress = (FRONT / "apple_cycle_egress.c").read_text(encoding="utf-8")
    helpers = renderer.replace("static inline ", "static ")
    code = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "apple_cycle_egress.h"
#include "video_output.h"
#define ATN_SCANNER_MAX_VERT_PAL 312u
#define ATN_SCANNER_MAX_VERT_NTSC 262u
static uint8_t s_vidhd_newvideo, s_gs_active, s_gs_newvideo, s_gs_screen_color;
static uint8_t s_gs_langsel, s_gs_wait_state, s_vidhd_border_color;
static uint16_t s_gs_recovery_records;
#define GS_GAP_QUEUE_BOUND 4160u
static uint8_t s_border_default_color = 6;
static uint8_t s_shr_cache_invalidate, s_gs_previous_shr_cell;
static uint32_t s_current_sw, s_scanner_frame_lines;
static uint32_t *g_pVideoAddress;
static volatile uint8_t aux_memory[2], main_memory[2];
volatile uint8_t *const g_aux_bank = aux_memory, *const g_main_bank = main_memory;
static int g_nVideoClockHorz, g_nVideoClockVert;
#define ATN_SCANNER_HORZ_START 25u
static uint16_t scanner_addr_hgr(int line, int cycle, uint32_t sw)
{ (void)line; (void)sw; return (uint16_t)(cycle - ATN_SCANNER_HORZ_START); }
static uint32_t g_aAppleWinBaseColors[16], s_aw_base_packed[16];
static uint32_t aw_pack_bgra(uint32_t c) { return 0xFF000000u | c; }
static unsigned resyncs;
static uint8_t s_shr_sync_hold, s_shr_sync_pending, s_vidhd_screen_color, s_vidhd_shadow;
static uint32_t g_acr_shr_mode_resyncs, clock_now;
static int drained = 1;
static uint32_t acr_cpu_cycles(void) { return clock_now; }
int apple_cycle_egress_drained(void) { return drained; }
static void apply_video_settings_if_changed(void) {}
static void gs_raster_state(uint64_t rec) { (void)rec; }
static void shr_mode_switch_resync(void) { ++resyncs; }
static uint32_t shr_palette_color(uint16_t base, uint8_t index)
{
    return 0xFF000000u | ((uint32_t)base << 8) | index;
}
"""
    palette_enum = renderer.index("enum {\n    AW_HGR_BLACK")
    code += renderer[palette_enum:renderer.index("};", palette_enum) + 2] + "\n"
    for name in (
        "vidhd_shr_enabled", "vidhd_bw_forced", "shr_render_cell_320",
        "shr_render_cell_640", "gs_set_video_register", "handle_gs_state_record",
        "handle_vidhd_io_record", "apple_cycle_renderer_sync_shr_mode",
        "aw_emit_duochrome_bits", "aw_bgr", "aw_palette_color", "aw_base_color", "step_dhgr_rgb",
    ):
        code += function(helpers, name)
    code += r"""
static void check_dhgr_colors(int native)
{
    for (unsigned i = 0; i < 16; ++i) {
        /* Repeating 4-bit pattern across two AUX/main byte pairs. */
        const unsigned bits = (i >> 1) | ((i & 1u) << 3);
        const uint32_t repeat = bits * 0x1111111u;
        g_aux_bank[0] = repeat & 127u;
        g_main_bank[0] = (repeat >> 7) & 127u;
        g_aux_bank[1] = (repeat >> 14) & 127u;
        g_main_bank[1] = (repeat >> 21) & 127u;
        s_aw_base_packed[i] = 0xFF880000u + i;
        const uint32_t expected = native ? apple_video_iigs_border_bgra(i) : s_aw_base_packed[i];
        static uint32_t pair[28];
        g_pVideoAddress = pair;
        for (g_nVideoClockHorz = 25; g_nVideoClockHorz <= 26; ++g_nVideoClockHorz)
            step_dhgr_rgb(0);
        for (unsigned x = 0; x < 28; ++x) assert(pair[x] == expected);
    }
}
int main(void)
{
    const uint64_t snapshot =
        ((uint64_t)ACE_RECORD_KIND_GS_STATE << ACE_BIT_RECORD_KIND_LO) |
        (1ULL << ACE_BIT_FRAME_EN) | (0x6AULL << ACE_BIT_GS_C022_LO) |
        (0xA0ULL << ACE_BIT_GS_C029_LO) | (0x10ULL << ACE_BIT_GS_C02B_LO) |
        (1ULL << ACE_BIT_GS_PHASE_LOCKED) | (1ULL << ACE_BIT_GS_FRAME_SELECTED) |
        (7ULL << ACE_BIT_GS_BORDER_LO) | (3ULL << ACE_BIT_SW_DHIRES);
    uint32_t pixels[32] = {0};
    handle_gs_state_record(snapshot);
    assert(s_gs_active && s_gs_screen_color == 0x6A && s_gs_newvideo == 0xA0);
    assert(s_vidhd_border_color == 7 && s_current_sw == 3);
    assert(s_scanner_frame_lines == 312 && vidhd_shr_enabled() && !vidhd_bw_forced());
    assert(aw_palette_color(AW_HGR_BLUE) == 0xFF2222FFu);
    assert(aw_palette_color(AW_HGR_ORANGE) == 0xFFFF6600u);
    assert(aw_palette_color(AW_HGR_GREEN) == 0xFF11DD00u);
    assert(aw_palette_color(AW_HGR_VIOLET) == 0xFFDD22DDu);
    /* Apple IIgs Technical Note 63, Table 1, expanded to BGRA. */
    static const uint32_t master[16] = {
        0xFF000000u, 0xFFDD0033u, 0xFF000099u, 0xFFDD22DDu,
        0xFF007722u, 0xFF555555u, 0xFF2222FFu, 0xFF66AAFFu,
        0xFF885500u, 0xFFFF6600u, 0xFFAAAAAAu, 0xFFFF9988u,
        0xFF11DD00u, 0xFFFFFF00u, 0xFF44FF99u, 0xFFFFFFFFu
    };
    for (unsigned i = 0; i < 16; ++i) {
        assert(apple_video_iigs_border_bgra(i) == master[i]);
        assert(aw_base_color((uint8_t)i) == master[i]);
        assert(apple_video_legacy_border_bgra(i) == (i == 12 ? 0xFF00DD00u : master[i]));
    }
    g_pVideoAddress = pixels;
    aw_emit_duochrome_bits(0x01, 4, 1);
    assert(pixels[0] == apple_video_iigs_border_bgra(6) && pixels[1] == pixels[0]);
    assert(pixels[2] == apple_video_iigs_border_bgra(10) && pixels[3] == pixels[2]);
    gs_set_video_register(0xC022, 0xA6);
    g_pVideoAddress = pixels;
    aw_emit_duochrome_bits(0x02, 2, 0);
    assert(pixels[0] == apple_video_iigs_border_bgra(6));
    assert(pixels[1] == apple_video_iigs_border_bgra(10));
    shr_render_cell_320(pixels, 0, 0x02010000, 2, 1);
    assert(pixels[0] == shr_palette_color(2, 0));
    assert(pixels[10] == shr_palette_color(2, 1));
    assert(pixels[12] == shr_palette_color(2, 1));
    assert(pixels[14] == shr_palette_color(2, 2));
    shr_render_cell_640(pixels, 1, 0x0000001B, 3);
    assert(pixels[16] == shr_palette_color(3, 8));
    assert(pixels[17] == shr_palette_color(3, 13));
    assert(pixels[18] == shr_palette_color(3, 2));
    assert(pixels[19] == shr_palette_color(3, 7));
    gs_set_video_register(0xC029, 0x40);
    assert(!vidhd_shr_enabled());
    check_dhgr_colors(1);
    s_gs_wait_state = 2;
    handle_gs_state_record(snapshot & ~(1ULL << (ACE_BIT_GS_C02B_LO + 4)));
    assert(s_gs_wait_state == 1 && s_scanner_frame_lines == 262);
    s_gs_recovery_records = GS_GAP_QUEUE_BOUND;
    handle_gs_state_record(snapshot);
    assert(!s_gs_wait_state && s_scanner_frame_lines == 312);
    handle_gs_state_record(snapshot & ~(1ULL << ACE_BIT_FRAME_EN));
    assert(!s_gs_active && !vidhd_shr_enabled());
    check_dhgr_colors(0);
    puts("Native and non-GS DHGR emit all 16 host colors across both cells");
    s_vidhd_newvideo = 0xE0;
    assert(vidhd_shr_enabled() && vidhd_bw_forced());
    assert(resyncs == 2);
    for (unsigned i = 0; i < 4; ++i) {
        clock_now += 10000;
        apple_cycle_renderer_sync_shr_mode(0);
    }
    assert(vidhd_shr_enabled() && resyncs == 2);
    handle_vidhd_io_record(0xC029ULL << ACE_BIT_IO_ADDR_LO);
    assert(!vidhd_shr_enabled() && resyncs == 3 && !g_acr_shr_mode_resyncs);
    apple_cycle_renderer_sync_shr_mode(1);
    clock_now += 70000;
    drained = 0;
    apple_cycle_renderer_sync_shr_mode(1);
    assert(!vidhd_shr_enabled());
    drained = 1;
    apple_cycle_renderer_sync_shr_mode(1);
    assert(vidhd_shr_enabled() && resyncs == 4 && g_acr_shr_mode_resyncs == 1);
    puts("Native state, SHR selection, color fill, 640 palettes, 50/60 Hz, recovery");
    return 0;
}
"""
    compiler = find_native_c_compiler()
    if compiler is None:
        raise RuntimeError("A native C compiler is required")
    raster = (Path(__file__).parent / "fixtures/iigs_video_raster_harness.c").read_text(encoding="utf-8")
    renderer_names = (
        "vidhd_shr_enabled", "vidhd_bw_forced", "shr_scanline_addr", "shr_pack_bgra",
        "shr_apply_c029_bw", "shr_read_palette_color", "shr_palette_color",
        "shr_render_cell_320", "shr_render_cell_640",
        "gs_set_video_register", "handle_gs_state_record", "gs_render_mono_cell", "gs_mix_dots",
        "gs_expand_cell", "gs_raster_cell",
        "gs_latch_scanline", "gs_crt_scanline", "gs_crt_finish_row",
        "gs_raster_visible_cycle", "shr4_magic_present", "legacy_a2li_signature_at",
        "legacy_a2li_hole", "legacy_load_hold_requested", "legacy_paged_mode",
        "gs_select_extended", "gs_extended_mode",
        "gs_raster_begin_frame", "gs_raster_drop", "gs_raster_time",
        "gs_raster_state", "apple_cycle_renderer_before_record", "phase_record_is_frame",
        "apple_cycle_renderer_needs_phase_lookahead", "dispatch_gs_record",
        "apple_cycle_renderer_note_aux_ctrl_write", "gs_raster_gap",
    )
    start = egress.index("            if (apple_cycle_renderer_before_record)")
    end = egress.index("            g_records_processed++;", start)
    border_defs = "\n".join(line for line in renderer.splitlines() if line.startswith("#define GS_BORDER_"))
    raster = raster.replace("/* RENDERER */", border_defs + "\n" +
                            "\n".join(function(helpers, n) for n in renderer_names))
    raster = raster.replace("/* EGRESS */", egress[start:end])
    with TemporaryDirectory() as tmp:
        for name, text in (("state", code), ("raster", raster)):
            source = Path(tmp) / f"{name}.c"
            binary = Path(tmp) / f"{name}.exe"
            source.write_text(text, encoding="utf-8")
            # The egress weak hooks and their fixture definitions share a TU.
            extra = ["-Wno-address"] if name == "raster" else []
            benchmark = ["--benchmark"] if name == "raster" and "--benchmark" in sys.argv else []
            if benchmark:
                extra.append("-O2")
            subprocess.run([str(compiler), "-std=c11", "-Wall", "-Wextra", "-Werror", *extra,
                            "-I", str(FRONT), str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary), *benchmark], check=True)


if __name__ == "__main__":
    main()


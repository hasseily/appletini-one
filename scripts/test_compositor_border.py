#!/usr/bin/env python3
"""Source regressions for the legacy-video border-ring compositor path."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
LAYOUT = ROOT / "ps_sources" / "frontend" / "compositor_layout.h"
COMPOSITOR = ROOT / "ps_sources" / "frontend" / "compositor.c"
COMPOSITOR_H = ROOT / "ps_sources" / "frontend" / "compositor.h"
FRONTEND_MAIN = ROOT / "ps_sources" / "frontend" / "main.c"
HANDOFF_C = ROOT / "ps_sources" / "frontend" / "apple_fb_handoff.c"
HANDOFF_H = ROOT / "ps_sources" / "frontend" / "apple_fb_handoff.h"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def test_layout() -> None:
    layout = LAYOUT.read_text(encoding="utf-8")

    expected = (
        "#define COMP_APPLE_WIDTH               560u",
        "#define COMP_APPLE_HEIGHT              192u",
        "#define COMP_APPLE_BORDER_H_CYCLES     2u",
        "#define COMP_APPLE_BORDER_V_LINES      16u",
        "#define COMP_BORDER_X_OFF    (comp_legacy_viewport.border_x)",
        "#define COMP_BORDER_Y_OFF    (comp_legacy_viewport.border_y)",
        "#define COMP_SUBWIN_X_OFF    (comp_legacy_viewport.x)",
        "#define COMP_SUBWIN_Y_OFF    (comp_legacy_viewport.y)",
        "#define COMP_SHR_BORDER_X_OFF    (comp_shr_viewport.border_x)",
        "#define COMP_SHR_BORDER_Y_OFF    (comp_shr_viewport.border_y)",
        "int x, y, width, height;",
        "int border_x, border_y, border_width, border_height;",
    )
    for text in expected:
        require(text in layout, f"missing layout contract: {text}")

    require(344 + 1232 <= 1920 and 92 + 896 <= 1080,
            "border ring must fit the 1080p output")
    require(344 + 28 * 2 == 400 and 92 + 16 * 4 == 156,
            "active image must stay at its existing output origin")
    shr_border_x = 320 - (400 - 344)
    shr_border_y = 140 - (156 - 92)
    shr_border_w = 1280 + 2 * (400 - 344)
    shr_border_h = 800 + 2 * (156 - 92)
    require((shr_border_x, shr_border_y, shr_border_w, shr_border_h) ==
            (264, 76, 1392, 928),
            "SHR ring must retain the legacy on-screen border thickness")
    require(shr_border_x >= 0 and shr_border_y >= 0 and
            shr_border_x + shr_border_w <= 1920 and
            shr_border_y + shr_border_h <= 1080,
            "expanded SHR ring must fit the output")
    widget = (1168, 110, 360, 28)
    require(344 <= widget[0] and 92 <= widget[1] and
            widget[0] + widget[2] <= 344 + 1232 and
            widget[1] + widget[3] <= 92 + 896,
            "disk widget must fit wholly inside the legacy border")
    require(shr_border_x <= widget[0] and shr_border_y <= widget[1] and
            widget[0] + widget[2] <= shr_border_x + shr_border_w and
            widget[1] + widget[3] <= shr_border_y + shr_border_h,
            "disk widget must fit wholly inside the SHR border")


def test_frame_coherent_color() -> None:
    header = HANDOFF_H.read_text(encoding="utf-8")
    source = HANDOFF_C.read_text(encoding="utf-8")

    require("void apple_fb_writer_publish_frame(uint32_t display_mode, uint8_t border_color);" in header and
            "uint8_t apple_fb_reader_border_color(void);" in header,
            "handoff API must publish and claim a frame-coherent border color")
    require("#define PUBLISHED_BORDER_COLOR_SHIFT 10u" in source and
            "handoff_published_border_color(published)" in source and
            "s_reader_border_color = handoff_published_border_color(published);" in source,
            "border nibble must share the atomic published-frame word")


def test_blit_and_flood_gating() -> None:
    source = COMPOSITOR.read_text(encoding="utf-8")
    tick = source[source.index("int compositor_tick(void)"):]

    require("src_w = (int)COMP_APPLE_VISIBLE_WIDTH;" in source and
            "src_h = (int)COMP_APPLE_VISIBLE_HEIGHT;" in source and
            "COMP_APPLE_ACTIVE_Y * COMP_APPLE_ROW_PIXELS" in source,
            "border on/off paths must select ring or active source geometry")
    require("static void draw_border_flood(uint16_t *fb," in source and
            "static void draw_solid_border_ring(uint16_t *fb," in source and
            source.count("fill_border_rect(") == 9,
            "flood and synthesized SHR ring must each use four rectangles")
    require("appletini_scanlines_keep_quarters(phase, vertical_scale, scanline_mode)" in source and
            "y + row - phase_origin_y" in source and
            "vertical_scale - 1U" in source,
            "border fills must follow the selected legacy or SHR scanline phase")
    border = source[source.index("static void draw_apple_border("):
                    source.index("static comp_viewport_t apple_picture_viewport(")]
    require("!s_border_enabled" in border and "if (s_border_flood != 0u)" in border and
            "native_gs ? apple_video_iigs_border_bgra(border_index)" in source and
            "apple_video_legacy_border_bgra(border_index)" in source and
            "s_border_flood ? flood_color(pixel)" in border and
            "draw_border_flood(fb," in border and
            border.count("color, s_scanlines_mode, vertical_scale);") == 2,
            "flood and synthetic ring must share the processed frame color and scanline phase")
    require("if (s_border_enabled && s_border_flood)" in tick and
            "0, COMP_OUT_WIDTH, 0, COMP_OUT_HEIGHT" in tick,
            "only an enabled flood should extend scanout effects over the full output")
    require("if (suppress_apple)" in tick and
            tick.index("if (suppress_apple)") < tick.index("draw_apple_subwindow(fb, apple_slot)"),
            "menu ownership must suppress the ring and flood with the Apple blit")


def test_shr_border_surrounds_video() -> None:
    source = COMPOSITOR.read_text(encoding="utf-8")
    frontend = FRONTEND_MAIN.read_text(encoding="utf-8")
    shr = source[
        source.index("if (display_mode == APPLE_FB_DISPLAY_MODE_SHR) {"):
        source.index("if (display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I) {")
    ]

    require("draw_apple_border(fb, &view, border_color, 1, scale);" in shr and
            "view->border_width, view->border_height" in source and
            "view->x, view->y, view->width, view->height" in source,
            "SHR must use its own ring geometry and scanline phase")
    require(shr.index("blit_apple_effects_scaled(") < shr.index("draw_apple_border(") <
            shr.index("draw_format_badge("),
            "SHR must reset effect history before drawing its border and badge")
    require("g_output_slot_apple_mode[slot] != next_mode" in frontend and
            "const uint32_t claimed_mode = apple_fb_reader_display_mode();" in frontend and
            "claimed_mode == APPLE_FB_DISPLAY_MODE_SHR" in frontend and
            "claimed_mode == APPLE_FB_DISPLAY_MODE_GS" in frontend and
            "0, 0, FB16_WIDTH, FB16_HEIGHT" in frontend,
            "mode transitions must restore the whole background from claimed geometry")


def test_synthesized_legacy_border() -> None:
    source = COMPOSITOR.read_text(encoding="utf-8")
    draw = source[source.index("static int draw_apple_subwindow"):
                  source.index("/* ---------- SuperSprite")]
    require("APPLE_FB_FORMAT_PAGE_FLIP_MERGE" in draw and
            "display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I ||" in draw and
            "const int synthetic_legacy_border =" in draw,
            "interlace and page-flip frames need borders synthesized from the claimed color")
    require("s_border_enabled != 0u && !synthetic_legacy_border" in draw,
            "synthetic borders must not read absent raster samples")
    woven = draw[draw.index("if (display_mode == APPLE_FB_DISPLAY_MODE_LEGACY_I) {"):
                 draw.index("const uint32_t *src;")]
    require("draw_apple_border(fb, &view, border_color, 1, scale);" in woven and
            "draw_apple_border(fb, &view, border_color, synthetic_legacy_border, (uint8_t)(2U * scale))" in draw,
            "woven and flip-merge frames need their respective vertical scale and frame color")


def test_format_badge_stays_on_active_image() -> None:
    source = COMPOSITOR.read_text(encoding="utf-8")
    legacy = source[
        source.index("const uint32_t *src;", source.index("static int draw_apple_subwindow")):
        source.index("return 1;", source.index("const uint32_t *src;"))
    ]

    require("draw_format_badge(fb,\n"
            "                          view.x, view.y, view.width);" in legacy and
            "draw_format_badge(fb, dst_x, dst_y, src_w * 2);" not in legacy,
            "legacy and IIgs badges must stay on the active image when border state changes")


def test_border_is_below_foreground_overlays() -> None:
    header = COMPOSITOR_H.read_text(encoding="utf-8")
    source = COMPOSITOR.read_text(encoding="utf-8")
    frontend = FRONTEND_MAIN.read_text(encoding="utf-8")
    tick = source[source.index("int compositor_tick(void)"):]
    compose = frontend[
        frontend.index("static int ui_compose_frame("):
        frontend.index("/* Adapter for the compositor's typed-erased callback contract. */")
    ]

    require("COMPOSITOR_UI_PHASE_BASE" in header and
            "COMPOSITOR_UI_PHASE_OVERLAY" in header,
            "compositor UI contract must expose base and foreground phases")
    require(tick.index("apple_fb_reader_claim()") <
            tick.index("COMPOSITOR_UI_PHASE_BASE") <
            tick.index("draw_apple_subwindow(fb, apple_slot)") <
            tick.index("COMPOSITOR_UI_PHASE_OVERLAY"),
            "claim before cleanup, then draw Apple border/video between base and foreground UI")
    base_return = compose.index("return menu_active;")
    require(compose.index("ui_prepare_static_background(fb, show_bezel);") < base_return and
            compose.index("debug_overlay_draw(fb, &debug_snapshot);") > base_return and
            compose.index("ui_draw_storage_activity(fb, s);") > base_return and
            compose.index("screenshot_service_draw_overlay(fb);") > base_return,
            "debug, storage, and status overlays must be confined to the post-Apple phase")


def test_pc_transporter_footprint_transition() -> None:
    source = COMPOSITOR.read_text(encoding="utf-8")
    frontend = FRONTEND_MAIN.read_text(encoding="utf-8")
    tick = source[source.index("int compositor_tick(void)"):]
    base = tick.index("COMPOSITOR_UI_PHASE_BASE")
    require(tick.index("read_pc_transporter_picture(&pc_transporter_picture)") <
            tick.index("if (pc_transporter_picture_active != s_pc_transporter_picture_active)") <
            tick.index("s_pc_transporter_picture_active = pc_transporter_picture_active;") <
            tick.index("compositor_request_full_refresh();") < base,
            "both Apple/CGA footprint transitions must invalidate before the base pass")
    require(tick.count("read_pc_transporter_picture(") == 1 and
            base < tick.index("if (pc_transporter_picture_active)") <
            tick.index("draw_pc_transporter_picture(fb, &pc_transporter_picture)") <
            tick.index("COMPOSITOR_UI_PHASE_OVERLAY"),
            "CGA must draw from the same state used to select the footprint")
    thunk = frontend[frontend.index("static int ui_compose_thunk("):]
    require(thunk.index("phase == COMPOSITOR_UI_PHASE_BASE") <
            thunk.index("compositor_full_refresh_active()") <
            thunk.index("ui_invalidate_static_backgrounds();") <
            thunk.index("return ui_compose_frame("),
            "the base pass must apply refresh before painting")
    invalidate_start = frontend.index("static void ui_invalidate_static_backgrounds(void)\n{")
    invalidate = frontend[invalidate_start:frontend.index("\n}", invalidate_start)]
    require("memset(g_output_slot_bg_generation, 0, sizeof(g_output_slot_bg_generation));"
            in invalidate,
            "refresh must invalidate every cached output slot")


def main() -> int:
    test_layout()
    test_frame_coherent_color()
    test_blit_and_flood_gating()
    test_shr_border_surrounds_video()
    test_synthesized_legacy_border()
    test_format_badge_stays_on_active_image()
    test_border_is_below_foreground_overlays()
    test_pc_transporter_footprint_transition()
    print("compositor border tests: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

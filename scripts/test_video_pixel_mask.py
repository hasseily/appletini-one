#!/usr/bin/env python3
"""Check RGB565 mask rounding and execute the compositor's bank/exclusion code."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

from test_joystick_config_menu import function

ROOT = Path(__file__).resolve().parents[1]


def main():
    source = (ROOT / "ps_sources/frontend/compositor.c").read_text()
    extracted = "\n".join(function(source, name) for name in (
        "compositor_set_video_pixel_mask", "compositor_video_pixel_mask", "compositor_set_video_tone",
        "compositor_frame_pixel_mask", "compositor_frame_output_size", "compositor_capture_output_frame",
        "compositor_pixel_mask_exclude", "pixel_mask_bounds", "pixel_mask_stage",
        "fb_last_latched_slot", "compositor_latched_framebuffer", "compositor_set_output_mode"))
    # The extractor returns the full function, including its signature.
    harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "compositor.h"
#include "video_pixel_mask.h"
#include "compositor_layout.h"
#include "display_modes.h"
static video_pixel_mask_frame_t s_pixel_mask[3], s_pixel_mask_uploaded[3];
static uint8_t s_pixel_mask_upload_valid[3], s_pixel_mask_supported;
static video_tone_t s_video_tone;
static video_tone_lut_t s_tone_lut;
static uint8_t s_pixel_mask_collecting, s_video_pixel_mask, s_force_full_refresh, s_writer_idx;
static uint8_t s_paused, s_published_idx, s_output_mode;
static uint32_t s_published_counter, s_composited_apple_seq;
static struct { int output_width, output_height; uint8_t output_mode; } s_picture_rect[3];
static uint32_t registers[256], writes;
#define FB_TONE_REG 10U
#define FB_BASE_ADDR_REG 0U
#define FB_STATUS_REG 1U
#define FB_LAST_LATCHED_REG 2U
#define FB_MASK_BANK_REG(slot,word) (64U + (slot)*32U + (word))
static unsigned tone_count[3];
static void write_reg(unsigned address, uint32_t value)
{
    if (address==FB_TONE_REG) {
        unsigned slot=value>>22, index=(value>>16)&63;
        assert(slot<3 && index==(tone_count[slot]%64));
        assert((uint16_t)value==s_tone_lut.rgb[index]);
        ++tone_count[slot];
    }
    registers[address]=value;
    ++writes;
}
#define REG_WRITE(address,value) write_reg(address,value)
#define REG_READ(address) (registers[(address)])
static void effect_clear_history(void) {}
static int fb16_set_size(int width, int height) { return width > 0 && height > 0; }
''' + extracted + r'''
static uint16_t oracle(unsigned p, unsigned mode, unsigned x, unsigned y)
{
    unsigned channels[3] = {p >> 11, (p >> 5) & 63, p & 31};
    unsigned bits[3] = {5,6,5}, out[3];
    for (unsigned c=0; c<3; ++c) {
        unsigned v = channels[c] * (1U << (8-bits[c])) +
                     channels[c] / (1U << (2*bits[c]-8));
        int dim = mode == 3 ? (x % 3 == 2 || y % 3 == 2) :
                  mode == 1 || mode == 2 ? c != (x+(mode==2 ? y%2 : 0))%3 : 0;
        if (mode == 4) {
            const int loss[2][2] = {{0,3},{2,4}};
            v -= v*loss[y%2][x%2]/16;
        } else if (dim) v -= v/4;
        out[c] = v / (1U << (8-bits[c]));
    }
    return (uint16_t)((out[0]<<11)|(out[1]<<5)|out[2]);
}
static void check_layout_viewports(void)
{
    unsigned cases = 0;
    for (unsigned mode = 0; mode < DISPLAY_MODE_COUNT; ++mode) {
        const display_mode_t *output = display_mode_get(mode);
        for (unsigned scale = 0; scale <= 2; ++scale) {
            comp_layout_set_size_multiplier((uint8_t)scale);
            assert(comp_layout_set_output_size(output->width, output->height));
            for (unsigned shr = 0; shr < 2; ++shr) {
                const comp_viewport_t *view = shr ? &comp_shr_viewport : &comp_legacy_viewport;
                for (unsigned border = 0; border < 2; ++border) {
                    const int x = border ? view->border_x : view->x;
                    const int y = border ? view->border_y : view->y;
                    const int width = border ? view->border_width : view->width;
                    const int height = border ? view->border_height : view->height;
                    const int x0 = x > 0 ? x : 0;
                    const int y0 = y > 0 ? y : 0;
                    const int x1 = x + width < output->width ? x + width : output->width;
                    const int y1 = y + height < output->height ? y + height : output->height;
                    video_pixel_mask_frame_t frame = {0};
                    assert(video_pixel_mask_clip_rect(&frame.viewport, x, y, width, height,
                                                      output->width, output->height));
                    assert(frame.viewport.x0 == x0 && frame.viewport.x1 == x1);
                    assert(frame.viewport.y0 == y0 && frame.viewport.y1 == y1);
                    for (unsigned mask = 1; mask <= 3; ++mask) {
                        frame.mode = (uint8_t)mask;
                        /* The first visible pixel starts phase zero even when
                         * the original Apple border extends outside the output. */
                        for (int dy = -1; dy < 6; ++dy) {
                            for (int dx = -1; dx < 6; ++dx) {
                                const uint16_t expected = dx < 0 || dy < 0 ? 65535 :
                                    oracle(65535, mask, (unsigned)dx, (unsigned)dy);
                                assert(video_pixel_mask_frame_rgb565(&frame, NULL, 65535,
                                                                     x0 + dx, y0 + dy) == expected);
                            }
                        }
                        assert(video_pixel_mask_frame_rgb565(&frame, NULL, 65535, x1, y0) == 65535);
                        assert(video_pixel_mask_frame_rgb565(&frame, NULL, 65535, x0, y1) == 65535);
                        assert(video_pixel_mask_frame_rgb565(&frame, NULL, 65535, x1 - 1, y1 - 1) ==
                               oracle(65535, mask, x1 - x0 - 1, y1 - y0 - 1));
                    }
                    if (border && scale != 1) {
                        if (!shr && output->width == 1360) assert(y == -64 && y0 == 0);
                        if (!shr && output->width == 1200) assert(x == -16 && y == -48 && x0 == 0 && y0 == 0);
                        if (shr && output->width == 1280) assert(x == -56 && x0 == 0);
                    }
                    ++cases;
                }
            }
        }
    }
    assert(cases == 72);
    comp_layout_set_size_multiplier(0);
    assert(comp_layout_set_output_size(1920, 1080));
    puts("PASS 72 real layout viewports: six resolutions, Max/1x/2x, legacy/SHR, borders on/off, clipped bounds and mask phase");
}
static void check_capture_snapshot(void)
{
    compositor_output_frame_t shot;
    s_writer_idx = s_published_idx = 0xFF;
    registers[FB_LAST_LATCHED_REG] = 0;
    memset(s_picture_rect, 0, sizeof(s_picture_rect));
    memset(&shot, 0xA5, sizeof(shot));
    assert(!compositor_capture_output_frame(NULL));
    assert(!compositor_capture_output_frame(&shot));
    assert(!shot.pixels && shot.slot == 0xFF && !shot.width && !shot.height);
    registers[FB_LAST_LATCHED_REG] = comp_out_slot_addr[1];
    assert(!compositor_capture_output_frame(&shot)); /* Uncomposed slot. */
    for (unsigned mode = 0; mode < DISPLAY_MODE_COUNT; ++mode) {
        const display_mode_t *output = display_mode_get(mode);
        s_picture_rect[1].output_width = output->width;
        s_picture_rect[1].output_height = output->height;
        s_picture_rect[1].output_mode = (uint8_t)mode;
        s_pixel_mask[1] = (video_pixel_mask_frame_t){.mode=2,.exclusion_count=1,
            .viewport={9,109,3,63},.excluded={{11,24,9,27}}};
        const video_pixel_mask_frame_t expected = s_pixel_mask[1];
        s_output_mode = (uint8_t)((mode+1) % DISPLAY_MODE_COUNT);
        s_video_pixel_mask = 3;
        assert(compositor_capture_output_frame(&shot));
        assert(shot.pixels == (const uint16_t *)(uintptr_t)comp_out_slot_addr[1]);
        assert(shot.slot == 1 && shot.mode == mode);
        assert(shot.width == output->width && shot.height == output->height);
        assert(memcmp(&shot.pixel_mask, &expected, sizeof(expected)) == 0);
        memset(&s_pixel_mask[1], 0, sizeof(s_pixel_mask[1]));
        compositor_set_video_pixel_mask(0);
        assert(memcmp(&shot.pixel_mask, &expected, sizeof(expected)) == 0);
        assert(video_pixel_mask_frame_rgb565(&shot.pixel_mask, NULL, 65535,9,3) ==
               oracle(65535, 2,0,0));
        /* A saved private snapshot survives a resolution switch, while live
         * slots become unavailable until a new complete frame is composed. */
        compositor_set_output_mode((uint8_t)((mode+1) % DISPLAY_MODE_COUNT));
        compositor_output_frame_t next;
        assert(!compositor_capture_output_frame(&next));
        assert(shot.width == output->width && shot.height == output->height && shot.mode == mode);
        assert(memcmp(&shot.pixel_mask, &expected, sizeof(expected)) == 0);
    }
    s_picture_rect[1].output_width = 800;
    s_picture_rect[1].output_height = 600;
    s_paused = 1;
    assert(!compositor_capture_output_frame(&shot));
    s_paused = 0;
    assert(compositor_capture_output_frame(&shot)); /* Menu: no Apple viewport is needed. */
    s_picture_rect[1].output_width = COMP_OUT_MAX_WIDTH + 1;
    assert(!compositor_capture_output_frame(&shot));
    s_picture_rect[1].output_width = 800;
    s_picture_rect[1].output_height = COMP_OUT_MAX_HEIGHT + 1;
    assert(!compositor_capture_output_frame(&shot));
    s_picture_rect[1].output_height = 600;
    registers[FB_LAST_LATCHED_REG] = 0;
    s_writer_idx = 0xFF;
    s_published_idx = 1;
    assert(compositor_capture_output_frame(&shot) && shot.slot == 1);
    s_published_idx = 0xFF;
    s_writer_idx = 1;
    assert(compositor_capture_output_frame(&shot) && shot.slot == 1);
    s_writer_idx = 0xFF;
    assert(!compositor_capture_output_frame(&shot));
    memset(s_picture_rect, 0, sizeof(s_picture_rect));
    compositor_set_output_mode(DISPLAY_MODE_DEFAULT);
    puts("PASS completed-frame snapshot: six modes, slot dimensions/mode/mask, private metadata, resolution invalidation, paused/uncomposed/invalid slots and early-boot fallback");
}
int main(void)
{
    check_layout_viewports();
    check_capture_snapshot();
    for (unsigned mode=0; mode<=4; ++mode)
        for (unsigned y=0; y<6; ++y)
            for (unsigned x=0; x<3; ++x)
                for (unsigned p=0; p<=65535; ++p)
                    assert(video_pixel_mask_rgb565(p,mode,x,y,0)==oracle(p,mode,x,y));
    video_pixel_mask_frame_t f = {.mode=2,.viewport={4,12,3,10},.exclusion_count=1,
                                  .excluded={{6,9,5,7}}};
    for (int y=-1;y<13;++y) for(int x=-1;x<15;++x) {
        int enabled=x>=4&&x<12&&y>=3&&y<10&&!(x>=6&&x<9&&y>=5&&y<7);
        assert(video_pixel_mask_frame_rgb565(&f,NULL,65535,x,y)==
               (enabled ? oracle(65535,2,x-4,y-3):65535));
    }
    assert(video_pixel_mask_frame_rgb565(NULL,NULL,123,4,3)==123);
    int output_width, output_height;
    assert(!compositor_frame_output_size(0,&output_width,&output_height));
    s_picture_rect[0].output_width=1360; s_picture_rect[0].output_height=768;
    assert(compositor_frame_output_size(0,&output_width,&output_height));
    assert(output_width==1360 && output_height==768);
    s_paused=1;
    assert(!compositor_frame_output_size(0,&output_width,&output_height));
    s_paused=0;
    assert(!compositor_frame_output_size(3,&output_width,&output_height));
    assert(!compositor_frame_output_size(0,NULL,&output_height));
    video_pixel_mask_rect_t clipped;
    assert(video_pixel_mask_clip_rect(&clipped,64,-64,1232,896,1360,768));
    assert(clipped.x0==64 && clipped.x1==1296 && clipped.y0==0 && clipped.y1==768);
    assert(video_pixel_mask_clip_rect(&clipped,-16,-48,1232,896,1200,800));
    assert(clipped.x0==0 && clipped.x1==1200 && clipped.y0==0 && clipped.y1==800);
    assert(!video_pixel_mask_clip_rect(&clipped,-20,0,10,10,1200,800));
    assert(clipped.x0==0 && clipped.x1==0);
    compositor_set_video_pixel_mask(3); assert(compositor_video_pixel_mask()==3 && s_force_full_refresh);
    compositor_set_video_pixel_mask(255); assert(compositor_video_pixel_mask()==0);
    s_writer_idx=1; s_pixel_mask[1]=f;
    compositor_pixel_mask_exclude(0,0,2,2); assert(s_pixel_mask[1].exclusion_count==1);
    s_pixel_mask_collecting=1;
    compositor_pixel_mask_exclude(-2,-3,4,5);
    assert(s_pixel_mask[1].exclusion_count==2);
    assert(s_pixel_mask[1].excluded[1].x0==0 && s_pixel_mask[1].excluded[1].x1==2);
    compositor_pixel_mask_exclude(1919,1079,9,9);
    assert(s_pixel_mask[1].excluded[2].x1==1920 && s_pixel_mask[1].excluded[2].y1==1080);
    compositor_pixel_mask_exclude(1920,0,9,9); assert(s_pixel_mask[1].exclusion_count==3);
    for(int i=0;i<5;++i) compositor_pixel_mask_exclude(0,0,1,1);
    assert(s_pixel_mask[1].mode==2 && s_pixel_mask[1].exclusion_count==8);
    compositor_pixel_mask_exclude(0,0,1,1); assert(s_pixel_mask[1].mode==0);
    assert(!compositor_frame_pixel_mask(3,&f) && !compositor_frame_pixel_mask(0,NULL));
    s_pixel_mask[1]=f; assert(compositor_frame_pixel_mask(1,&f));
    pixel_mask_stage(1); assert(writes==0); /* Old PL capability bypass. */
    s_pixel_mask_supported=1; pixel_mask_stage(1); assert(writes==20);
    assert(registers[96]==0x3e400000 && registers[97]==0x12);
    assert(registers[98]==0x000c0004 && registers[99]==0x000a0003);
    assert(registers[100]==0x00090006 && registers[101]==0x00070005);
    for(unsigned i=0;i<256;++i) if(i<96 || i>=116) assert(registers[i]==0);
    pixel_mask_stage(1); assert(writes==20);
    s_pixel_mask[1].mode=3; pixel_mask_stage(1); assert(writes==40 && registers[97]==0x13);
    video_tone_lut_t identity;
    video_tone_build(&identity, VIDEO_TONE_DEFAULT);
    f.mode=0;
    f.tone=VIDEO_TONE_DEFAULT;
    for(unsigned p=0;p<65536;++p)
        assert(video_pixel_mask_frame_rgb565(&f,&identity,p,4,3)==p);
    compositor_set_video_tone((video_tone_t){0,100,200,0});
    assert((s_tone_lut.rgb[0]==0) && ((s_tone_lut.rgb[63]>>5)==63));
    assert((s_tone_lut.rgb[8]&31)==16 && ((s_tone_lut.rgb[16]>>5)&63)==32);
    f.tone=s_video_tone;
    for(unsigned mode=0;mode<4;mode++) {
        f.mode=mode;
        for(unsigned p=0;p<65536;p++) {
            unsigned r=p>>11,g=(p>>5)&63,b=p&31;
            unsigned q=((unsigned)(sqrt(r*31.0)+0.5)<<11)|
                       ((unsigned)(sqrt(g*63.0)+0.5)<<5)|(unsigned)(sqrt(b*31.0)+0.5);
            assert(video_pixel_mask_frame_rgb565(&f,&s_tone_lut,p,4,3)==(mode ? oracle(q,mode,0,0) : q));
            assert(video_pixel_mask_frame_rgb565(&f,&s_tone_lut,p,6,5)==p);
            assert(video_pixel_mask_frame_rgb565(&f,&s_tone_lut,p,12,5)==p);
        }
    }
    f.mode=0;
    s_pixel_mask[1]=f;
    pixel_mask_stage(1);
    assert(writes==124 && registers[97]==0x310 && registers[10]==(1U<<22 | 63U<<16 | 63U<<5));
    for(unsigned i=0;i<1000;++i)pixel_mask_stage(1);
    assert(writes==124);
    compositor_pixel_mask_exclude(1,1,10,10);
    assert(s_pixel_mask[1].exclusion_count==2);
    pixel_mask_stage(1); assert(writes==144);
    for(unsigned i=0;i<7;++i) compositor_pixel_mask_exclude(1,1,10,10);
    assert(!s_pixel_mask[1].tone.gamma);
    for(unsigned slot=0;slot<3;slot++) {
        s_pixel_mask[slot]=f;
        pixel_mask_stage(slot);
        assert(tone_count[slot]==64);
        assert(registers[FB_MASK_BANK_REG(slot,1)]==(0x110U | (slot<<9)));
    }
    unsigned stable=writes;
    for(unsigned i=0;i<1000;++i)pixel_mask_stage(i%3);
    assert(writes==stable);
    s_pixel_mask[0].viewport=(video_pixel_mask_rect_t){0,1920,0,1080};
    s_pixel_mask[0].phase_x=2;
    s_pixel_mask[0].phase_y=5;
    pixel_mask_stage(0);
    assert(registers[FB_MASK_BANK_REG(0,1)]==(0x110U | (2U<<12) | (5U<<16)));
    assert(writes==stable+20 && tone_count[0]==64);
    /* 1080p, 2x, Flood, border at (344,92). Bit 11 must stay clear. */
    s_pixel_mask[2].viewport=(video_pixel_mask_rect_t){0,1920,0,1080};
    s_pixel_mask[2].mode=APPLETINI_VIDEO_PIXEL_MASK_APERTURE;
    s_pixel_mask[2].phase_x=1;
    s_pixel_mask[2].phase_y=4;
    pixel_mask_stage(2);
    assert(registers[FB_MASK_BANK_REG(2,1)]==0x00041511U);
    assert(writes==stable+40 && tone_count[2]==64);
    /* Only Dot Mask sets bit 11. A scale change must not reload tone. */
    s_pixel_mask[2].mode=APPLETINI_VIDEO_PIXEL_MASK_DOT;
    s_pixel_mask[2].dot_2x=1;
    s_pixel_mask[2].phase_x=0;
    s_pixel_mask[2].phase_y=3;
    pixel_mask_stage(2);
    assert(registers[FB_MASK_BANK_REG(2,1)]==0x00030d14U);
    s_pixel_mask[2].dot_2x=0;
    s_pixel_mask[2].phase_y=1;
    pixel_mask_stage(2);
    assert(registers[FB_MASK_BANK_REG(2,1)]==0x00010514U);
    assert(writes==stable+80 && tone_count[2]==64);
    /* Changing only black level must refresh the table once per output slot. */
    compositor_set_video_tone((video_tone_t){0,100,200,10});
    for(unsigned slot=0;slot<3;slot++) {
        s_pixel_mask[slot].tone=s_video_tone;
        pixel_mask_stage(slot);
        assert(tone_count[slot]==128);
    }
    stable=writes;
    for(unsigned i=0;i<1000;++i)pixel_mask_stage(i%3);
    assert(writes==stable);
    for(int black=-25; black<=25; ++black) {
        video_tone_t t=VIDEO_TONE_DEFAULT;
        t.black_level=black;
        assert(video_tone_active(t)==(black!=0));
        for(int top=31; top<=63; top+=32) {
            for(int n=0; n<=top; ++n) {
                int adjusted=100*n + black*(top-n);
                unsigned expected=adjusted<0 ? 0 : (adjusted+50)/100;
                assert(video_tone_channel(t,n,top)==expected);
            }
        }
    }
    compositor_set_video_tone((video_tone_t){-100,100,100,0});
    for(unsigned i=0;i<64;i++)assert(!s_tone_lut.rgb[i]);
    compositor_set_video_tone((video_tone_t){100,100,100,0});
    for(unsigned i=0;i<32;i++)assert(s_tone_lut.rgb[i]==65535);
    compositor_set_video_tone((video_tone_t){0,0,100,0});
    for(unsigned i=0;i<32;i++)assert(s_tone_lut.rgb[i]==0x8410);
    compositor_set_video_tone(VIDEO_TONE_DEFAULT);
    assert(!s_video_tone.gamma);
    puts("PASS RGB565 neutral, brightness, black level, contrast, gamma, all masks and zero uploads in steady state");
    puts("PASS 5,898,240 mask values, viewport phase/exclusions, clipping, overflow, frozen slots, bank caching and legacy PL bypass");
}
'''
    tick = function(source, "compositor_tick")
    assert tick.index("pixel_mask_stage(s_writer_idx)") < tick.index('"dsb sy"') < tick.index("REG_WRITE(FB_BASE_ADDR_REG")
    assert "video_pixel_mask_clip_rect(&mask->viewport" in tick
    assert tick.index("s_picture_rect[s_writer_idx].output_mode = s_output_mode") < tick.index("REG_WRITE(FB_BASE_ADDR_REG")
    compiler = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or "E:/AMDDesignTools/2025.2/tps/mingw/10.0.0/win64.o/nt/bin/gcc.exe"
    env = dict(os.environ, PATH=str(Path(compiler).parent)+os.pathsep+os.environ.get("PATH", ""))
    with tempfile.TemporaryDirectory(prefix="mask-check-") as directory:
        path = Path(directory)
        (path / "mask.c").write_text(harness)
        subprocess.run([compiler,"-std=c11","-O2","-Wall","-Wextra","-Werror",
                        "-I"+str(ROOT / "ps_sources/frontend"),str(path / "mask.c"),
                        str(ROOT / "ps_sources/frontend/compositor_layout.c"),
                        "-lm","-o",str(path / "mask.exe")],check=True,env=env)
        subprocess.run([str(path / "mask.exe")],check=True,env=env)


if __name__ == "__main__":
    main()

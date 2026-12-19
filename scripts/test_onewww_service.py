"""Check ONEWWW failure paths with the host compiler."""
from pathlib import Path
import gzip
import os
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/onewww-service"
SRC = ROOT / "ps_sources/frontend"
OUT.mkdir(parents=True, exist_ok=True)
source = (SRC / "onewww.c").read_text()
code = r"""
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "http_core.h"
#include "../lib/lodepng.h"
static struct {
    uint8_t *body;
    size_t body_length, body_capacity;
    char pending[HTTP_URL_MAX], message[200];
    int mode, abort, closing, dirty, top, selected;
} s;
enum { M_VIEW };
static int stopped(void) { return 1; }
static int (*onewww_pause)(void) = stopped;
static int onewww_task_active(void) { return 0; }
static int onewww_task_resume(void) { abort(); }
static int onewww_page_build(const uint8_t *data, size_t n, void *a, void *b, int c)
{
    const char *text = (const char *)data;
    assert(!onewww_pause && strlen(text) == n && strstr(text, "&lt;link&gt;"));
    assert(strstr(text, "&amp;") && !strstr(text, "<link>"));
    return -1;
}
"""
code += re.search(r"^#define SHEET_MAX .*$", source, re.M)[0] + "\n"
for name in ["body_free", "body_add", "gunzip", "say", "note_escape", "show_note", "task_stop"]:
    code += re.search(r"^static \w+ " + name + r"\([^;]*?\)\n\{.*?^\}", source, re.M | re.S)[0] + "\n"
code += r"""
int main(void)
{
    memset(s.pending, '&', sizeof(s.pending)-1);
    memcpy(s.pending, "<link>", 6);
    s.abort = s.closing = 1;
    show_note("<link>", "<link>");
    assert(onewww_pause == stopped && s.message[0]);
    task_stop();
    assert(!s.abort && !s.closing);
    for (int i = 0; i < 3; ++i) {
        FILE *file = fopen(i == 0 ? "full" : i == 1 ? "over" : "cut", "rb");
        uint8_t data[4096];
        assert(file);
        size_t size = fread(data, 1, sizeof(data), file);
        fclose(file);
        assert(!body_add(data, size, SHEET_MAX));
        assert((gunzip(SHEET_MAX) == 0) == (i == 0));
        if (i == 0) assert(s.body_length == SHEET_MAX && body_add(data, 1, SHEET_MAX));
        body_free();
    }
    return 0;
}
"""
(OUT / "check.c").write_text(code)
exe = OUT / "check.exe"
subprocess.run([os.environ.get("CC") or shutil.which("gcc"), "-std=c11", "-I", SRC,
                OUT / "check.c", SRC / "../lib/lodepng.c", "-o", exe], check=True)
sheet = b"x" * (1024 * 1024)
(OUT / "full").write_bytes(gzip.compress(sheet))
(OUT / "over").write_bytes(gzip.compress(sheet + b"x"))
(OUT / "cut").write_bytes(gzip.compress(sheet)[:-32])
subprocess.run([exe], check=True, cwd=OUT)

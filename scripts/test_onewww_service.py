"""Check ONEWWW failure paths with the host compiler."""
from pathlib import Path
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
static struct {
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
for name in ["say", "note_escape", "show_note", "task_stop"]:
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
    return 0;
}
"""
(OUT / "check.c").write_text(code)
exe = OUT / "check.exe"
subprocess.run([os.environ.get("CC") or shutil.which("gcc"), "-std=c11", "-I", SRC,
                OUT / "check.c", "-o", exe], check=True)
subprocess.run([exe], check=True)

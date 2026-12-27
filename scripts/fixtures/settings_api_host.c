#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "settings_api.h"

static unsigned sets, saves;
static uint8_t buf[512], prev[512];
static unsigned word(int i) {return buf[i] | (buf[i+1] << 8);}
static int send(unsigned op, unsigned id, const char *s)
{
    uint8_t d[128] = {2, op, id, id >> 8};
    size_t len = strlen(s);
    memcpy(d+4, s, len);
    return settings_api_control(d, len+4);
}
static int select_part(unsigned op, unsigned id, unsigned offset)
{
    uint8_t d[6] = {2, op, id, id >> 8, offset, offset >> 8};
    return settings_api_control(d, 6);
}
static uint8_t backend(void *ctx, uint8_t op, const char *key, const char *value, settings_reply_t *r)
{
    assert(!ctx);
    assert(settings_api_status(buf)==128 && buf[15]==1);
    assert(send(1,999,"")==0x70);
    r->config_version = 126;
    r->live_speed = 6;
    r->slots_valid = 1;
    r->slots = 0x90;
    r->length = 790;
    for(int i=0; i<r->length; ++i) r->text[i] = i % 123 + 1;
    if(op==SETTINGS_READ || op==SETTINGS_REVERT) return SETTINGS_OK;
    ++sets;
    if (!strcmp(key,"video.resolution")) {
        assert(!strcmp(value,"1200x800"));
        if (op==SETTINGS_KEEP) {++saves; return SETTINGS_OK;}
        r->preview_mode = 1;
        return SETTINGS_PREVIEW;
    }
    if (!strcmp(key,"reset")) { settings_api_reset(); return SETTINGS_OK; }
    strcpy(r->message,"In RAM only.");
    return SETTINGS_UNSAVED;
}
static void poll(unsigned now, int open)
{
    settings_api_poll(now,open,backend,NULL);
    settings_api_status(buf);
}
int main(void)
{
    settings_api_reset();
    assert(settings_api_status(buf)==128 && !memcmp(buf,"ACFG",4) && buf[4]==2 && !buf[15]);
    assert(settings_api_control(NULL,0)==0x22);
    assert(send(8,1,"")==0x21 && send(1,0,"")==0x22);
    assert(send(2,1,"k=\nv")==0x22 && send(2,1,"k=v=x")==0x22 && send(2,1,"=v")==0x22);
    assert(!send(1,256,"") && send(1,257,"")==0x70);
    assert(settings_api_status(buf)==128 && buf[15]==1 && word(96)==256);
    poll(0,0);
    assert(buf[15]==2 && word(8)==790 && word(12)==384 && buf[98]==6 && buf[99]==0x90);
    memcpy(prev,buf,512);
    assert(settings_api_status(buf)==512 && !memcmp(prev,buf,512));
    assert(select_part(3,257,384)==0x22 && select_part(3,256,791)==0x22);
    assert(!select_part(3,256,768) && settings_api_status(buf)==150);
    assert(word(10)==768 && word(12)==22 && buf[128]==768%123+1);
    assert(!select_part(3,256,384) && settings_api_status(buf)==512 && word(10)==384);
    assert(!send(2,1,"a=b")); poll(0,1); assert(buf[5]==5 && !sets);
    assert(!send(2,2,"a=b")); poll(0,0); assert(buf[5]==4 && buf[14]==12);
    assert(!send(2,3,"video.resolution=1200x800")); poll(1000,0);
    assert(word(102)==3 && settings_api_preview_mode()==1 && !saves);
    settings_api_preview_result(1);
    assert(!select_part(4,4,22)); poll(2000,0); assert(buf[5]==3 && !saves);
    assert(!select_part(4,5,3)); poll(2999,0);
    assert(!word(102) && saves==1 && !buf[5]);
    assert(!send(2,6,"video.resolution=1200x800")); poll(0xfffffff0U,0);
    settings_api_preview_result(1);
    poll(15001,0); assert(!word(102) && settings_api_preview_mode()==255);
    assert(!select_part(4,7,6)); poll(15002,0); assert(buf[5]==3 && saves==1);
    assert(!send(2,8,"video.resolution=1200x800")); poll(23000,0);
    assert(!select_part(5,9,8)); poll(23001,0); assert(!word(102) && saves==1);
    assert(!send(2,10,"video.resolution=1200x800")); poll(24000,0);
    settings_api_preview_result(0); poll(24001,0); assert(!word(102) && buf[5]==SETTINGS_FAILED);
    assert(!send(2,11,"reset=1")); poll(25000,0); assert(!buf[15]);
    assert(!send(2,12,"foo=1")); settings_api_reset(); poll(25001,0); assert(!buf[15]);
    puts("PASS settings service queue, framing, retry, reset, busy, unsaved and resolution rollback");
}

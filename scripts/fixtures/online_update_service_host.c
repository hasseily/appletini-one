/* Production SD updater with modeled HTTP/FatFs. Only the test of a
 * subsequent Golden boot installs the image into a memory buffer. */
#include <setjmp.h>
#include "online_update_bundle.h"
#include "online_update_service.h"
#include "http_service.h"
#include "ff.h"
#include "mbedtls/sha256.h"
#include "multiboot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *path; unsigned char *data; size_t length; } input_t;
static input_t documents[5];
#define SLOTS 320U
static struct { char path[200]; unsigned char *data; size_t size; int used,open,dir; } fs[SLOTS];
static int multi, rename_injected;
static jmp_buf power_cut;
static unsigned handles,creates,renames,unlinks,writes,reads,starts,releases,cancels,polls;
static int readonly_sd,write_error,short_write,sync_error,close_error,read_error,rename_error,unlink_error,rename_race;
static unsigned byte_limit,fail_after;
static const char *scenario;
static http_status_t status_http;
static uint8_t owner;
static int occupied,which;
static size_t delivered,consumed;
static unsigned char retained[ONLINE_UPDATE_JSON_BYTES];
static unsigned char ring[4096];
static size_t ring_bytes;
/* Fault controls for transport diagnostics and restart preparation. */
static int inject_source=-1,inject_start_rc,inject_transport_rc,poison_cancel_status,inject_old_request;
static unsigned inject_http_status,inject_verify;
static unsigned built_request_mask,old_header_rejections;
enum { CANCEL_UNBLOCKED, CANCEL_RESTORE_PENDING, CANCEL_TRANSPORT_ACTIVE, CANCEL_OTHER_FAILURE };
static int cancel_block;
static unsigned cancel_attempts;
static int is(const char *name) { return !strcmp(scenario,name); }
static int same(const char *a,const char *b)
{
    while (*a&&*b) {
        unsigned x=(unsigned char)*a++,y=(unsigned char)*b++;
        if (x>='a'&&x<='z') x-=32;
        if (y>='a'&&y<='z') y-=32;
        if (x!=y) return 0;
    }
    return *a==*b;
}
static int find(const char *path)
{ for (unsigned i=0;i<SLOTS;++i) if (fs[i].used&&same(fs[i].path,path)) return (int)i; return -1; }
static int make(const char *path,const void *bytes,size_t n)
{
    assert(find(path)<0);
    for (unsigned i=0;i<SLOTS;++i) if (!fs[i].used) {
        memset(&fs[i],0,sizeof fs[i]);fs[i].used=1;strcpy(fs[i].path,path);
        fs[i].data=malloc(n?n:1);assert(fs[i].data);if(n)memcpy(fs[i].data,bytes,n);fs[i].size=n;return (int)i;
    }
    assert(!"fixture filesystem full");return -1;
}
FRESULT f_stat(const char *path,FILINFO *out)
{
    memset(out,0,sizeof *out);
    if (!strcmp(path,"0:")||!strcmp(path,"0:/")) { out->fattrib=AM_DIR;return FR_OK; }
    int slot=find(path);if(slot<0)return FR_NO_FILE;out->fsize=fs[slot].size;
    if(fs[slot].dir)out->fattrib=AM_DIR;
    return FR_OK;
}
FRESULT f_mount(FATFS *volume,const char *path,int now)
{ (void)volume;(void)path;(void)now;assert(!"must not remount an already ready volume");return FR_DISK_ERR; }
FRESULT f_open(FIL *file,const char *path,int mode)
{
    int slot=find(path);
    if (mode&FA_WRITE) {
        assert((mode&FA_CREATE_NEW)&&!(mode&FA_CREATE_ALWAYS));
        assert(strstr(path,".part")!=NULL || (multi && same(path,"0:/MTU1.STG")));
        if(readonly_sd)return FR_WRITE_PROTECTED;
        if(slot>=0)return FR_EXIST;
        slot=make(path,NULL,0);if(strstr(path,".part"))++creates;
    } else if(slot<0)return FR_NO_FILE;
    assert(!fs[slot].open);++fs[slot].open;++handles;
    file->slot=slot;file->position=0;file->size=fs[slot].size;file->mode=mode;return FR_OK;
}
FRESULT f_close(FIL *file)
{
    assert(handles&&fs[file->slot].open);
    if(close_error)return FR_DISK_ERR;
    --fs[file->slot].open;--handles;return FR_OK;
}
FRESULT f_write(FIL *file,const void *data,UINT n,UINT *got)
{
    ++writes;*got=0;assert(file->mode&FA_WRITE);assert(fs[file->slot].open);
    if(write_error)return FR_DISK_ERR;
    if(short_write&&n)--n;
    size_t end=file->position+n;
    unsigned char *p=realloc(fs[file->slot].data,end?end:1);assert(p);
    fs[file->slot].data=p;memcpy(p+file->position,data,n);
    if(end>fs[file->slot].size)fs[file->slot].size=end;
    file->size=fs[file->slot].size;file->position=end;*got=n;return FR_OK;
}
FRESULT f_read(FIL *file,void *data,UINT n,UINT *got)
{
    ++reads;*got=0;assert(fs[file->slot].open);
    if(read_error)return FR_DISK_ERR;
    size_t available=fs[file->slot].size-file->position;if(n>available)n=(UINT)available;
    memcpy(data,fs[file->slot].data+file->position,n);file->position+=n;*got=n;return FR_OK;
}
FRESULT f_lseek(FIL *file,size_t offset)
{ assert(fs[file->slot].open);if(offset>fs[file->slot].size)return FR_DISK_ERR;file->position=offset;return FR_OK; }
FRESULT f_sync(FIL *file)
{ assert(fs[file->slot].open);return sync_error?FR_DISK_ERR:FR_OK; }
FRESULT f_unlink(const char *path)
{
    ++unlinks;
    assert(strstr(path,".part")!=NULL || (multi && (strstr(path,".bak") || strstr(path,"MTU1."))));
    if(unlink_error)return FR_DISK_ERR;
    int slot=find(path);if(slot<0)return FR_NO_FILE;assert(!fs[slot].open);
    free(fs[slot].data);memset(&fs[slot],0,sizeof fs[slot]);return FR_OK;
}
FRESULT f_rename(const char *old,const char *next)
{
    int slot=find(old);assert(slot>=0&&!fs[slot].open);
    if (!multi) assert(strstr(old,".part")&&!strstr(next,".part"));
    if (is("multi-rollback")&&!rename_injected&&same(next,"0:/FIRMWARE-MULTITINI.BIN")) {
        rename_injected=1;return FR_DISK_ERR;
    }
    if(rename_error)return FR_DISK_ERR;
    if(rename_race&&find(next)<0) { make(next,"RACE",4);rename_race=0;return FR_EXIST; }
    if(find(next)>=0)return FR_EXIST;
    if(is("multi-cut-stage") && same(next,"0:/MTU1.PUB")) longjmp(power_cut,1);
    strcpy(fs[slot].path,next);++renames;
    if ((is("multi-cut-member") && same(next,"0:/multitini/cores/amiga/core.cfg") && strstr(old,".part")) ||
        (is("multi-cut-final") && same(next,"0:/MTU1.FIN")) ||
        ((is("multi-cut-ready") || is("multi-cut-golden")) && same(next,"0:/FIRMWARE-MULTITINI.BIN")))
        longjmp(power_cut,1);
    return FR_OK;
}
FRESULT f_mkdir(const char *path) {
    assert(multi && !strncmp(path,"0:/multitini",12));
    fs[make(path,NULL,0)].dir=1;
    return FR_OK;
}

uint8_t http_service_getowner(void) { return owner; }
int http_service_active(void)
{ return status_http.state>=HTTP_S_PREPARE && status_http.state<=HTTP_S_READ; }
static unsigned occurrences(const char *text,const char *needle)
{ unsigned count=0;while((text=strstr(text,needle))!=NULL){++count;text+=strlen(needle);}return count; }
static int build_actual_request(const http_request_t *request)
{
    http_url_t url;char wire[4096],old_headers[2048];
    assert(!http_url_parse(request->url,&url));
    int n=http_request_build(&url,request->method,request->headers,request->body_length,0,wire,sizeof wire);
    assert(n>0&&(size_t)n<sizeof wire);
    assert(occurrences(wire,"\r\nAccept-Encoding: identity\r\n")==1);
    assert(occurrences(wire,"\r\nUser-Agent:")==1&&strstr(wire,"User-Agent: Appletini-Updater\r\n"));
    if(which==0||which==3)assert(strstr(wire,"Accept: application/vnd.github+json\r\n")&&strstr(wire,"X-GitHub-Api-Version: 2022-11-28\r\n"));
    else assert(strstr(wire,"Accept: application/octet-stream\r\n"));
    built_request_mask|=1U<<which;
    /* Exact old producer bug: append the formerly supplied forbidden header
     * to the current producer's actual header block, without mirroring it. */
    n=snprintf(old_headers,sizeof old_headers,"%sAccept-Encoding: identity\r\n",request->headers);
    assert(n>0&&(size_t)n<sizeof old_headers);
    int old=http_request_build(&url,request->method,old_headers,request->body_length,0,wire,sizeof wire);
    assert(old==HTTP_FORMAT);++old_header_rejections;
    return inject_old_request&&which==inject_source?old:0;
}
int http_service_start_owned(const http_request_t *request,uint8_t who)
{
    if(occupied)return HTTP_E_BUSY;
    assert(who==HTTP_OWNER_UPDATE);assert(!strcmp(request->method,"GET"));assert(!request->body_length);
    ++starts;
    if(!strcmp(request->url,ONLINE_UPDATE_API_URL))which=0;
    else if(multi && !strcmp(request->url,ONLINE_UPDATE_MULTI_API_URL))which=3;
    else if(multi && !strcmp(request->url,ONLINE_UPDATE_MULTI_PREFIX "M0.9.1/Multitini-091.zip"))which=4;
    else if(strstr(request->url,"/FIRMWARE.BIN"))which=1;
    else if(strstr(request->url,"/BOOT.BIN"))which=2;
    else assert(!"unexpected updater URL");
    int framed=build_actual_request(request);if(framed)return framed;
    if(which==inject_source&&inject_start_rc)return inject_start_rc;
    occupied=1;owner=who;ring_bytes=delivered=consumed=0;
    memset(&status_http,0,sizeof status_http);status_http.state=HTTP_S_READ;
    status_http.retained=request->retain;status_http.status=200;status_http.headers_ready=1;
    strcpy(status_http.url,request->url);
    if(which==inject_source&&inject_http_status)status_http.status=(uint16_t)inject_http_status;
    assert((which==0||which==3)==!!request->retain);
    status_http.content_length_known=1;
    status_http.content_length=(uint32_t)documents[which].length;
    if((is("boot-extra-chunked")&&which==2)||(is("image-extra-chunked")&&which==1))status_http.content_length_known=0;
    if(is("http404")&&which==1)status_http.status=404;
    if(is("redirect-assets")&&which==1)strcpy(status_http.url,"https://release-assets.githubusercontent.com/github-production-release-asset/checked.bin");
    if(is("redirect-objects")&&which==1)strcpy(status_http.url,"https://objects.githubusercontent.com/github-production-release-asset/checked.bin");
    if(is("redirect-evil")&&which==1)strcpy(status_http.url,"https://github.com.evil.test/checked.bin");
    if(is("redirect-http")&&which==1)strcpy(status_http.url,"http://github.com/checked.bin");
    if(is("redirect-port")&&which==1)strcpy(status_http.url,"https://github.com:444/checked.bin");
    if(is("redirect-api-evil")&&which==0)strcpy(status_http.url,"https://api.github.com.evil.test/latest");
    return 0;
}
int http_service_cancel_owned(uint8_t who)
{
    if(!occupied||owner!=who)return HTTP_E_BUSY;
    ++cancel_attempts;
    status_http.state=cancel_block==CANCEL_TRANSPORT_ACTIVE?HTTP_S_READ:HTTP_S_FAILED;
    if(cancel_block) {
        status_http.ethernet_restore_pending=(uint8_t)(cancel_block!=CANCEL_OTHER_FAILURE);
        return HTTP_E_IO;
    }
    ++cancels;occupied=0;owner=HTTP_OWNER_NONE;ring_bytes=0;
    status_http.ethernet_restore_pending=0;status_http.result=HTTP_E_CANCELLED;
    if(poison_cancel_status) {status_http.status=599;status_http.verify=0xdeadbeefU;}
    return 0;
}
int http_service_release_owned(uint8_t who)
{
    if(!occupied||owner!=who||status_http.state!=HTTP_S_DONE||ring_bytes)return HTTP_E_BUSY;
    ++releases;occupied=0;owner=HTTP_OWNER_NONE;return 0;
}
void http_service_status(http_status_t *out)
{ *out=status_http;out->buffered=(uint32_t)ring_bytes;out->body_bytes=(uint32_t)delivered; }
size_t http_service_read_owned(uint8_t who,uint8_t *out,size_t capacity)
{
    if(!occupied||owner!=who)return 0;
    assert(which!=0);size_t n=ring_bytes;if(n>capacity)n=capacity;
    memcpy(out,ring,n);memmove(ring,ring+n,ring_bytes-n);ring_bytes-=n;consumed+=n;return n;
}
const uint8_t *http_service_retained_owned(uint8_t who,size_t *length)
{
    *length=0;if(!occupied||owner!=who||!status_http.retained)return NULL;
    assert(which==0||which==3);*length=delivered;return retained;
}
static void pump(void)
{
    if(!occupied||status_http.state==HTTP_S_FAILED||status_http.state==HTTP_S_DONE)return;
    if(which==inject_source&&inject_transport_rc) {
        status_http.state=HTTP_S_FAILED;status_http.result=inject_transport_rc;
        status_http.status=0;status_http.verify=inject_verify;return;
    }
    if(is("http-fail")&&which==1&&delivered>=fail_after) {
        status_http.state=HTTP_S_FAILED;status_http.result=HTTP_E_TIMEOUT;return;
    }
    size_t n=documents[which].length-delivered;
    if(which==1&&byte_limit&&delivered>=byte_limit)n=0;
    if(n>(multi?4096U:337U))n=multi?4096U:337U;
    if(((is("boot-extra-chunked")&&which==2)||(is("image-extra-chunked")&&which==1))&&
       delivered<documents[which].length-13&&n>documents[which].length-13-delivered)
        n=documents[which].length-13-delivered;
    if(which==1&&byte_limit&&n>byte_limit-delivered)n=byte_limit-delivered;
    if(which==0||which==3) {
        assert(delivered+n<=sizeof retained);
        memcpy(retained+delivered,documents[which].data+delivered,n);
    } else {
        if(n>sizeof ring-ring_bytes)n=sizeof ring-ring_bytes;
        memcpy(ring+ring_bytes,documents[which].data+delivered,n);ring_bytes+=n;
    }
    delivered+=n;
    if(delivered==documents[which].length || (which==1&&byte_limit&&delivered>=byte_limit))status_http.state=HTTP_S_DONE;
}
static online_update_snapshot_t snapshot(void)
{ online_update_snapshot_t out;online_update_status(&out);return out; }
static void step(uint8_t allowed,uint8_t busy)
{ ++polls;pump();online_update_poll(allowed,busy); }
static void terminal(void)
{
    for(unsigned i=0;i<20000&&online_update_active();++i)step(1,0);
    assert(!online_update_active());assert(!handles);assert(owner==HTTP_OWNER_NONE);
}
static void load(input_t *in,const char *path)
{
    FILE *file=fopen(path,"rb");assert(file);assert(!fseek(file,0,SEEK_END));long n=ftell(file);assert(n>=0);
    assert(!fseek(file,0,SEEK_SET));in->data=malloc((size_t)n+1);assert(in->data);
    in->length=(size_t)n;assert(fread(in->data,1,in->length,file)==in->length);fclose(file);in->path=path;
}
static void expect_old(const char *path,const char *text)
{ int slot=find(path);assert(slot>=0&&fs[slot].size==strlen(text)&&!memcmp(fs[slot].data,text,strlen(text))); }

static void check_api_restart(int deferred)
{
    inject_source=0;
    inject_http_status=504;
    poison_cancel_status=1;
    cancel_block=deferred?CANCEL_RESTORE_PENDING:CANCEL_UNBLOCKED;
    step(1,0);
    assert(snapshot().state==ONLINE_UPDATE_CHECKING && owner==HTTP_OWNER_UPDATE);
    step(1,0);

    online_update_snapshot_t failed=snapshot();
    assert(failed.state==ONLINE_UPDATE_FAILED && failed.result==ONLINE_UPDATE_E_HTTP);
    assert(failed.http_status==504 && !strcmp(failed.stage,"Release response"));
    assert(!handles && !creates && !renames && !*online_update_ready_path());
    assert(online_update_active()==deferred && cancel_attempts==1);

    assert(online_update_prepare_restart()==0);
    assert(cancel_attempts==(unsigned)(1+deferred));
    if(deferred) {
        assert(online_update_active() && owner==HTTP_OWNER_UPDATE && !cancels);
        assert(!http_service_active() && status_http.ethernet_restore_pending);
        cancel_block=CANCEL_TRANSPORT_ACTIVE;
        assert(online_update_prepare_restart()==HTTP_E_BUSY && cancel_attempts==3);
        assert(http_service_active() && status_http.ethernet_restore_pending && owner==HTTP_OWNER_UPDATE);
        cancel_block=CANCEL_OTHER_FAILURE;
        assert(online_update_prepare_restart()==HTTP_E_BUSY && cancel_attempts==4);
        assert(!http_service_active() && !status_http.ethernet_restore_pending && owner==HTTP_OWNER_UPDATE);
        cancel_block=CANCEL_UNBLOCKED;
        assert(online_update_prepare_restart()==0 && cancel_attempts==5);
    }
    online_update_snapshot_t after=snapshot();
    assert(after.state==failed.state && after.result==failed.result && after.http_status==failed.http_status);
    assert(!strcmp(after.stage,failed.stage) && !strcmp(after.detail,failed.detail));
    assert(!online_update_active() && owner==HTTP_OWNER_NONE && cancels==1);
    assert(!handles && !creates && !renames && !*online_update_ready_path());
    printf("PASS %s preserves release 504/-215 across restart preparation\n",scenario);
}

static int installed_read(void *ctx,uint32_t offset,void *dst,uint32_t length)
{
    int slot=*(int *)ctx;
    memset(dst,0xff,length);
    if(offset>=MB_MULTITINI_OFFSET && offset-MB_MULTITINI_OFFSET<fs[slot].size) {
        unsigned start=offset-MB_MULTITINI_OFFSET;
        assert(length<=fs[slot].size-start);
        memcpy(dst,fs[slot].data+start,length);
    }
    return 0;
}

static int memory_read(void *ctx, uint32_t offset, void *dst, uint32_t n)
{ memcpy(dst, (uint8_t *)ctx + offset, n); return 0; }
static int memory_program(void *ctx, uint32_t offset, const void *src, uint32_t n)
{ memcpy((uint8_t *)ctx + offset, src, n); return 0; }
static int memory_erase(void *ctx, uint32_t offset, uint32_t n)
{ memset((uint8_t *)ctx + offset, 0xff, n); return 0; }

static int check_multitini(char **argv)
{
    const char *cfg="0:/multitini/cores/amiga/core.cfg";
    const char *media="0:/multitini/cores/amiga/media/Work.adf";
    const char *rom="0:/multitini/cores/amiga/roms/kick.rom";
    const char *fw="0:/FIRMWARE-MULTITINI.BIN";
    multi=1; scenario=argv[1];
    load(&documents[0],argv[2]);load(&documents[2],argv[3]);
    load(&documents[3],argv[4]);load(&documents[4],argv[5]);
    make(cfg,"old",3);make(media,"my disk",7);make(rom,"my rom",6);
    if (is("multi-pending")) make(fw,"old-fw",6);
    make("0:/user.po","keep",4);
    online_update_init("F1.3.3","B2.0.5");
    online_update_enable_multitini(is("multi-current")?"M0.9.1":
        is("multi-newer")?"M0.9.2dev1":is("multi-first")?"":"M0.9.1dev1",
        is("multi-b1") || is("multi-real"));
    step(1,0);terminal();
    online_update_snapshot_t s=snapshot();
    assert(built_request_mask & (1U<<3));
    if(is("multi-app-failed")) assert(s.state==ONLINE_UPDATE_FAILED);
    else assert((s.available_mask&3U)==3U && s.state==ONLINE_UPDATE_AVAILABLE);
    if(is("multi-missing")||is("multi-current")||is("multi-newer")) {
        assert(!(s.available_mask&4U) && online_update_start(ONLINE_UPDATE_MULTITINI)<0);
        assert(s.multitini_failed==is("multi-missing"));
        printf("PASS %s independent update check\n",scenario);return 0;
    }
    assert((s.available_mask&4U) && !strcmp(s.latest_m,"M0.9.1"));
    if(is("multi-conflict")) make("0:/FIRMWARE.BIN","foreign",7);
    if(is("multi-part")) make("0:/MTU0000.part","foreign",7);
    if(is("multi-short")) short_write=1;
    if(is("multi-read")) read_error=1;
    const char *ok = "0:/FIRMWARE-MULTITINI.OK";
    if (is("multi-cut-member") || is("multi-cut-final") || is("multi-cut-stage"))
        make(ok,"stale",5);
    if (setjmp(power_cut)) {
        assert(!handles);
        if (is("multi-cut-golden")) {
            int slot = find(fw);
            mb_reader_t reader = { fs[slot].data, memory_read, (uint32_t)fs[slot].size };
            mb_flash_t nor = { malloc(MB_FLASH_SIZE), memory_read, memory_erase,
                               memory_program, MB_FLASH_SIZE };
            mb_image_t installed;
            memset(nor.context, 0xff, MB_FLASH_SIZE);
            assert(!f_rename(fw,ok));
            assert(update_bundle_recover(&nor,0) && find("0:/MTU0000.bak") >= 0);
            assert(mb_install(&nor,&reader,&installed)==MB_OK);
            assert(!update_bundle_recover(&nor,0));
            free(nor.context);
        } else assert(!update_bundle_recover(NULL,0));
        assert(!update_bundle_recover(NULL,0));
        int published = is("multi-cut-golden") || is("multi-cut-ready");
        expect_old(cfg,published?"new":"old");
        if (!published) expect_old(ok,"stale");
        expect_old(media,"my disk");
        assert((find(fw)>=0) == is("multi-cut-ready"));
        assert(find("0:/MTU0000.bak")<0 && find("0:/MTU0000.part")<0);
        printf("PASS %s repeat recovery\n", scenario);
        return 0;
    }
    assert(!online_update_start(ONLINE_UPDATE_MULTITINI));
    while(online_update_active() && polls<30000U) {
        step(1,0);
        if(is("multi-cancel")&&creates>=2U) online_update_cancel();
    }
    s=snapshot();
    assert(!online_update_active()&&!handles&&owner==HTTP_OWNER_NONE);
    expect_old(media,"my disk");expect_old(rom,"my rom");expect_old("0:/user.po","keep");
    if(is("multi-real")||is("multi-success")||is("multi-first")||is("multi-app-failed")) {
        if(s.state!=ONLINE_UPDATE_READY) fprintf(stderr,"%s rc=%d %s\n",s.stage,s.result,s.detail);
        assert(s.state==ONLINE_UPDATE_READY && !strcmp(online_update_ready_path(),fw));
        FILE *manifest=fopen(argv[6],"rb");assert(manifest);
        char path[200],hex[65];unsigned total=0;
        while(fscanf(manifest,"%64s %199[^\n]\n",hex,path)==2) {
            int slot=find(path);assert(slot>=0);
            uint8_t digest[32];char actual[65];
            assert(!mbedtls_sha256(fs[slot].data,fs[slot].size,digest,0));
            for(unsigned i=0;i<32;++i) sprintf(actual+i*2,"%02x",digest[i]);
            assert(!strcmp(actual,hex));++total;
        }
        fclose(manifest);
        assert(total && creates==total);
        int slot=find(fw);
        char version[32];
        const mb_flash_t flash={&slot,installed_read,NULL,NULL,MB_FLASH_SIZE};
        assert(mb_multitini_installed_version(&flash,version,sizeof version)==MB_OK);
        assert(!strcmp(version,"M0.9.1"));
        printf("PASS %s %u file hashes, user disks and ROMs preserved\n",scenario,total);
    } else {
        assert(s.state==(is("multi-cancel")?ONLINE_UPDATE_CANCELLED:ONLINE_UPDATE_FAILED));
        if(is("multi-rollback"))assert(rename_injected);
        if(is("multi-conflict"))expect_old("0:/FIRMWARE.BIN","foreign");
        if(is("multi-part"))expect_old("0:/MTU0000.part","foreign");
        if(is("multi-digest"))assert(!creates&&s.result==ONLINE_UPDATE_E_DIGEST);
        if (is("multi-pending")) expect_old(fw,"old-fw");
        else assert(find(fw)<0);
        expect_old(cfg,"old");
        assert(find("0:/multitini/cores/amiga/core.bin")==-1);
        assert(!*online_update_ready_path());
        printf("PASS %s rc=%d original files intact\n",scenario,s.result);
    }
    for(unsigned i=0;i<SLOTS;++i) if(fs[i].used) {
        assert(!strstr(fs[i].path,".bak"));
        if(!is("multi-part"))assert(!strstr(fs[i].path,".part"));
    }
    return 0;
}

int main(int argc,char **argv)
{
    if(argc==7) return check_multitini(argv);
    assert(argc==5);scenario=argv[1];load(&documents[0],argv[2]);load(&documents[1],argv[3]);load(&documents[2],argv[4]);
    const char *installed_f=is("current")||is("firmware-current")?"F1.3.4":is("downgrade")?"F9.0.0":"F1.3.3";
    const char *installed_b=is("current")||is("boot-current")?"B2.0.6":is("downgrade")?"B9.0.0":"B2.0.5";
    online_update_init(installed_f,installed_b);
    if(is("http-owner-busy")) {
        occupied=1;owner=HTTP_OWNER_NET;status_http.state=HTTP_S_READ;
        online_update_poll(1,0);
        assert(owner==HTTP_OWNER_NET&&!cancels&&!starts);printf("PASS owner-busy %d\n",snapshot().result);return 0;
    }
    step(0,1);assert(!starts&&!online_update_active());
    if(is("cancel-before-start")) {
        online_update_set_check_wait(ONLINE_UPDATE_WAIT_LINK);
        step(1,0);
        assert(snapshot().check_wait==ONLINE_UPDATE_WAIT_LINK && !starts);
        online_update_cancel();step(1,0);assert(!starts&&!online_update_active());
        puts("PASS cancel-before-auto-check");return 0;
    }
    if(is("restart-api-504")||is("restart-api-504-restore")) {
        check_api_restart(is("restart-api-504-restore"));
        return 0;
    }
    step(1,0);
    if(is("restart-cancel-checking")) {
        online_update_expire_check();
        assert(snapshot().state==ONLINE_UPDATE_CHECKING && http_service_active());
        assert(online_update_prepare_restart()==0);
        assert(snapshot().state==ONLINE_UPDATE_CANCELLED && snapshot().result==ONLINE_UPDATE_E_CANCELLED);
        assert(!online_update_active() && !online_update_check_wait() && owner==HTTP_OWNER_NONE);
        assert(cancel_attempts==1 && !handles && !creates && !renames);
        puts("PASS restart synchronously cancels an active release check");return 0;
    }
    if(is("api-owner-change")) {
        for(unsigned i=0;i<100&&!snapshot().total;++i)step(1,0);
        assert(snapshot().total&&owner==HTTP_OWNER_UPDATE);
        unsigned before=cancels;owner=HTTP_OWNER_NET;
        step(1,0);assert(!online_update_active()&&snapshot().state==ONLINE_UPDATE_FAILED);
        assert(owner==HTTP_OWNER_NET&&cancels==before&&!creates);puts("PASS retained API owner changed safely");return 0;
    }
    terminal();
    online_update_snapshot_t state=snapshot();
    if(is("check-invalid")||is("redirect-api-evil")||is("boot-extra-chunked")) {
        if(is("boot-extra-chunked"))assert(state.result==ONLINE_UPDATE_E_LENGTH&&state.available_mask==1);
        assert(state.state==ONLINE_UPDATE_FAILED&&!creates&&!renames);printf("PASS check-invalid %d\n",state.result);return 0;
    }
    if(is("current")||is("downgrade")||is("no-assets")) {
        assert(state.state==ONLINE_UPDATE_CURRENT&&!state.available_mask&&!creates);
        assert(online_update_start(ONLINE_UPDATE_FIRMWARE)<0);assert(online_update_start(ONLINE_UPDATE_BOOT)<0);
        printf("PASS %s %s %s\n",scenario,state.latest_f,state.latest_b);return 0;
    }
    assert(state.state==(is("bad-boot-fw-available")?ONLINE_UPDATE_FAILED:ONLINE_UPDATE_AVAILABLE));
    assert(!strcmp(state.latest_f,is("missing-fw")?"":"F1.3.4"));
    assert(!strcmp(state.latest_b,is("missing-boot")||is("bad-boot-fw-available")?"":"B2.0.6"));
    unsigned expected_mask=is("boot-current")||is("missing-boot")||is("bad-boot-fw-available")?1U:
                           is("firmware-current")||is("missing-fw")?2U:3U;
    assert(state.available_mask==expected_mask);
    if(is("boot-current")) { assert(online_update_start(ONLINE_UPDATE_BOOT)<0);printf("PASS boot-independent-current\n");return 0; }
    if(is("start-owner-busy")) {
        unsigned old_cancels=cancels;
        occupied=1;owner=HTTP_OWNER_NET;status_http.state=HTTP_S_READ;
        assert(!online_update_start(ONLINE_UPDATE_FIRMWARE));
        for(unsigned i=0;i<20&&online_update_active();++i)step(1,0);
        assert(!online_update_active()&&!handles&&!renames&&owner==HTTP_OWNER_NET&&cancels==old_cancels);
        assert(find("0:/FIRMWARE.BIN.part")<0);puts("PASS start-owner-busy keeps other owner");return 0;
    }
    if(is("root-conflict"))make("0:/FIRMWARE.BIN","OLD FIRMWARE",12);
    if(is("alternate-conflict"))make("0:/FIRMWARE-APPLETINI.BIN","OTHER",5);
    if(is("part-conflict")||is("power-leftover"))make("0:/FIRMWARE.BIN.part","FOREIGN PART",12);
    if(is("old-boot-preserved"))make("0:/BOOT.BIN","OLD BOOT",8);
    if(is("readonly"))readonly_sd=1;
    if(is("write-fail"))write_error=1;
    if(is("short-write"))short_write=1;
    if(is("sync-fail"))sync_error=1;
    if(is("close-fail"))close_error=1;
    if(is("read-fail"))read_error=1;
    if(is("rename-fail"))rename_error=1;
    if(is("rename-race"))rename_race=1;
    if(is("truncated"))byte_limit=(unsigned)documents[1].length-17;
    if(is("http-fail"))fail_after=337;
    int use_boot=is("boot-success")||is("firmware-current")||is("missing-fw");
    if(is("missing-fw"))assert(online_update_start(ONLINE_UPDATE_FIRMWARE)<0);
    if(is("missing-boot"))assert(online_update_start(ONLINE_UPDATE_BOOT)<0);
    int start_result=online_update_start(use_boot?ONLINE_UPDATE_BOOT:ONLINE_UPDATE_FIRMWARE);
    if(is("alternate-conflict")||is("sibling-race")) {
        assert(!start_result);
        if(is("sibling-race")) {
            step(1,0);
            assert(handles==1);
            make("0:/FIRMWARE-MULTITINI.BIN","OTHER",5);
        }
        terminal();
        assert(snapshot().result==ONLINE_UPDATE_E_CONFLICT&&!renames);
        assert(find("0:/FIRMWARE.BIN.part")<0 && find("0:/FIRMWARE.BIN")<0);
        assert(creates==(unsigned)is("sibling-race"));
        expect_old(is("sibling-race")?"0:/FIRMWARE-MULTITINI.BIN":"0:/FIRMWARE-APPLETINI.BIN","OTHER");
        printf("PASS %s preserved pending firmware\n",scenario);return 0;
    }
    if(is("root-conflict")||is("part-conflict")||is("power-leftover")) {
        if(!start_result)terminal();
        assert(!creates&&!renames&&!unlinks);expect_old(is("root-conflict")?"0:/FIRMWARE.BIN":"0:/FIRMWARE.BIN.part",is("root-conflict")?"OLD FIRMWARE":"FOREIGN PART");
        printf("PASS %s %d\n",scenario,snapshot().result);return 0;
    }
    assert(!start_result);
    if(is("restart-block-active-download")||is("restart-block-part-cleanup")) {
        const char *part="0:/FIRMWARE.BIN.part";
        for(unsigned i=0;i<20&&(!handles||!http_service_active());++i)step(1,0);
        assert(handles==1 && owner==HTTP_OWNER_UPDATE && find(part)>=0);
        unsigned before_cancel=cancel_attempts;
        assert(online_update_prepare_restart()==HTTP_E_BUSY && cancel_attempts==before_cancel);
        assert(snapshot().state==ONLINE_UPDATE_DOWNLOADING && handles==1 && find(part)>=0);
        if(is("restart-block-part-cleanup")) {
            inject_source=1;inject_transport_rc=HTTP_E_TIMEOUT;unlink_error=1;
            cancel_block=CANCEL_RESTORE_PENDING;
            for(unsigned i=0;i<20&&snapshot().state!=ONLINE_UPDATE_FAILED;++i)step(1,0);
            assert(snapshot().state==ONLINE_UPDATE_FAILED && snapshot().result==HTTP_E_TIMEOUT);
            assert(!handles && find(part)>=0 && online_update_active());
            assert(owner==HTTP_OWNER_UPDATE && !http_service_active() && status_http.ethernet_restore_pending);
            unsigned before_unlink=unlinks;
            assert(online_update_prepare_restart()==HTTP_E_BUSY && unlinks==before_unlink+1);
            assert(find(part)>=0 && !renames);
            unlink_error=0;
            assert(online_update_prepare_restart()==0 && unlinks==before_unlink+2);
            assert(find(part)<0 && online_update_active() && owner==HTTP_OWNER_UPDATE);
            cancel_block=CANCEL_UNBLOCKED;
            assert(online_update_prepare_restart()==0 && !online_update_active() && owner==HTTP_OWNER_NONE);
        }
        printf("PASS %s blocks restart while the updater owns the file\n",scenario);return 0;
    }
    if(is("cancel-restore")||is("completion-restore")) {
        cancel_block=CANCEL_RESTORE_PENDING;
        if(is("cancel-restore")) {
            for(unsigned i=0;i<20&&(!occupied||!snapshot().received);++i)step(1,0);
            assert(occupied&&owner==HTTP_OWNER_UPDATE);online_update_cancel();
        }
        for(unsigned i=0;i<20000&&snapshot().state!=ONLINE_UPDATE_FAILED;++i)step(1,0);
        assert(online_update_active()&&owner==HTTP_OWNER_UPDATE&&!handles&&!renames);
        assert(snapshot().result==(is("cancel-restore")?ONLINE_UPDATE_E_CANCELLED:HTTP_E_IO));
        assert(online_update_start(ONLINE_UPDATE_FIRMWARE)==HTTP_E_BUSY);
        cancel_block=CANCEL_UNBLOCKED;terminal();assert(!renames&&find("0:/FIRMWARE.BIN.part")<0);
        printf("PASS %s heldHTTPowner across deferredrestore; noverify/publish\n",scenario);return 0;
    }
    if(is("cancel")||is("cancel-revoked")||is("lost-allowed")||is("storage-busy")||is("cleanup-retry")) {
        for(unsigned i=0;i<10&&!snapshot().received;++i)step(1,0);
        assert(snapshot().received||!online_update_active());
        if(is("cleanup-retry"))unlink_error=1;
        if(is("cancel-revoked")) {
            online_update_cancel();step(0,0);
            assert(snapshot().state==ONLINE_UPDATE_CANCELLED && snapshot().result==ONLINE_UPDATE_E_CANCELLED);
        } else if(is("cancel")||is("cleanup-retry"))online_update_cancel();
        else if(is("lost-allowed"))step(0,0);
        else step(1,1);
        for(unsigned i=0;i<10&&online_update_active();++i)step(1,0);
        if(is("cleanup-retry")) { assert(online_update_active());unlink_error=0; }
        terminal();assert(!renames&&find("0:/FIRMWARE.BIN")<0&&find("0:/FIRMWARE.BIN.part")<0);
        assert(snapshot().state==ONLINE_UPDATE_CANCELLED||snapshot().state==ONLINE_UPDATE_FAILED);
        printf("PASS %s cleanup, owner released\n",scenario);return 0;
    }
    if(is("close-fail")) {
        for(unsigned i=0;i<20000&&online_update_active()&&!handles;++i)step(1,0);
        for(unsigned i=0;i<20000&&online_update_active()&&snapshot().state!=ONLINE_UPDATE_FAILED;++i)step(1,0);
        assert(handles&&online_update_active());close_error=0;
    }
    terminal();state=snapshot();
    if(is("success")||use_boot||is("old-boot-preserved")||is("missing-boot")||
       is("bad-boot-fw-available")||is("redirect-assets")||is("redirect-objects")||is("cancel-ready")) {
        unsigned kind=use_boot?2:1;
        const char *path=kind==2?"0:/BOOT.BIN":"0:/FIRMWARE.BIN";
        int slot=find(path);assert(state.state==ONLINE_UPDATE_READY&&slot>=0&&renames==1);
        assert(fs[slot].size==documents[kind].length&&!memcmp(fs[slot].data,documents[kind].data,fs[slot].size));
        assert(!strcmp(online_update_ready_path(),path));assert(!handles&&!occupied);
        if(is("old-boot-preserved"))expect_old("0:/BOOT.BIN","OLD BOOT");
        if(is("cancel-ready")) {
            online_update_set_check_wait(ONLINE_UPDATE_WAIT_IP);
            online_update_expire_check();
            step(1,0);
            assert(!online_update_check_wait() && snapshot().check_timeout==ONLINE_UPDATE_WAIT_IP);
            assert(!strcmp(online_update_ready_path(),path) && !occupied && !handles && !unlinks);
            online_update_set_check_wait(ONLINE_UPDATE_WAIT_DHCP);
            assert(!snapshot().check_timeout);
            online_update_cancel();
            step(1,0);
            assert(snapshot().check_wait==ONLINE_UPDATE_WAIT_NONE && !strcmp(online_update_ready_path(),path));
            online_update_cancel();assert(!*online_update_ready_path()&&snapshot().state==ONLINE_UPDATE_CANCELLED);
            assert(find(path)==slot&&!unlinks);
        }
        /* A repeated init/check cannot remove the already prepared root file. */
        online_update_init(installed_f,installed_b);
        assert(find(path)==slot&&fs[slot].size==documents[kind].length&&
               !memcmp(fs[slot].data,documents[kind].data,fs[slot].size));
    } else {
        assert(state.state==ONLINE_UPDATE_FAILED&&state.result<0&&!renames);
        assert(!*online_update_ready_path());assert(find("0:/FIRMWARE.BIN.part")<0);
        if(is("rename-race"))expect_old("0:/FIRMWARE.BIN","RACE");
        else assert(find("0:/FIRMWARE.BIN")<0);
    }
    printf("PASS %s state=%u result=%d starts=%u writes=%u reads=%u polls=%u\n",scenario,state.state,state.result,starts,writes,reads,polls);
    return 0;
}

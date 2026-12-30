/* Multitini publishes a ZIP32 installer with a root firmware copy and an
 * sd/ tree. Never extract arbitrary archive paths or prune the card. */
#include "online_update_bundle.h"
#include "../lib/crc32.h"
#include "../lib/lodepng.h"
#include "../lib/multiboot.h"
#include "ff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 256U
#define MAX_PATH_BYTES 192U
#define MAX_TOTAL (256U * 1024U * 1024U)
#define BLOCK_BYTES (128U * 1024U)
#define FW_PATH "0:/" ONLINE_UPDATE_MULTI_FILE
#define FW_DONE "0:/FIRMWARE-MULTITINI.OK"

/* The name of a single immutable record identifies the publication phase. */
enum { STAGE, PUBLISH, FIRMWARE, COMPLETE };
static const char *const records[] = {
    "0:/MTU1.STG", "0:/MTU1.PUB", "0:/MTU1.FIN", "0:/MTU1.OK"
};
typedef struct {
    uint32_t size, crc, original, skip;
    char path[MAX_PATH_BYTES];
} entry_t;
typedef struct {
    uint32_t crc, count;
    entry_t entries[MAX_FILES];
} record_t;


typedef struct {
    const uint8_t *data;
    uint32_t packed, size, crc;
    uint8_t deflated, skip, staged, saved, published, original;
    char path[MAX_PATH_BYTES];
} member_t;

static struct {
    member_t files[MAX_FILES], duplicate;
    unsigned count, index;
    uint8_t require_b1, open, reading, recorded, phase;
    uint8_t *bytes;
    uint32_t offset;
    FIL file;
    union { uint8_t block[BLOCK_BYTES]; record_t record; };
} bundle;

static uint32_t zip_le16(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t zip_le32(const uint8_t *p)
{
    return zip_le16(p) | (zip_le16(p+2) << 16);
}

static int unpack(const member_t *m, uint8_t **out)
{
    size_t size = 0;
    *out = NULL;
    if (m->deflated) {
        LodePNGDecompressSettings settings;
        lodepng_decompress_settings_init(&settings);
        settings.max_output_size = m->size ? m->size : 1U;
        if (lodepng_inflate(out, &size, m->data, m->packed, &settings) || size != m->size)
            return ONLINE_UPDATE_E_ARCHIVE;
    } else {
        if (m->packed != m->size) return ONLINE_UPDATE_E_ARCHIVE;
        *out = malloc(m->size ? m->size : 1U);
        if (!*out) return ONLINE_UPDATE_E_MEMORY;
        memcpy(*out, m->data, m->size);
    }
    return crc32_finish(crc32_update(crc32_init(), *out, m->size)) == m->crc ?
           0 : ONLINE_UPDATE_E_ARCHIVE;
}

/* FAT is case insensitive. Reject alternate spellings, short-name aliases,
 * traversal, drive prefixes and names that FatFs would silently trim. */
static int safe_name(const uint8_t *name, uint32_t n)
{
    if (!n || n >= MAX_PATH_BYTES) return 0;
    for (uint32_t i=0; i<n; ++i) {
        uint8_t c=name[i];
        if (c<32 || c>126 || strchr(":\\*?\"<>|~", c)) return 0;
        if ((!i || name[i-1]=='/') && (c=='.' || c==' ' || c=='/')) return 0;
        if ((i+1==n || name[i+1]=='/') && (c=='.' || c==' ')) return 0;
    }
    return 1;
}

static void lower_path(char *dst, const char *src)
{
    while (*src) {
        char c=*src++;
        *dst++=(c>='A' && c<='Z') ? (char)(c+32) : c;
    }
    *dst=0;
}

static int parse_zip(const uint8_t *zip, uint32_t size)
{
    if (size<22U || size>ONLINE_UPDATE_ZIP_LIMIT) return ONLINE_UPDATE_E_ARCHIVE;
    const uint8_t *end=zip+size-22U;
    uint32_t entries=zip_le16(end+10), at=zip_le32(end+16), limit=size-22U, data_limit=at;
    uint32_t total=0;
    unsigned firmware=0;
    if (zip_le32(end)!=0x06054b50U || zip_le32(end+4) || zip_le16(end+20) ||
        entries!=zip_le16(end+8) || entries>MAX_FILES+1U || at>limit ||
        zip_le32(end+12)!=limit-at) return ONLINE_UPDATE_E_ARCHIVE;
    /* Always publish firmware last, independent of ZIP ordering. */
    member_t fw={0};
    for (unsigned i=0; i<entries; ++i) {
        if (limit-at<46U) return ONLINE_UPDATE_E_ARCHIVE;
        const uint8_t *c=zip+at, *name=c+46;
        uint32_t len=zip_le16(c+28), span=46U+len+zip_le16(c+30)+zip_le16(c+32);
        uint32_t offset=zip_le32(c+42), method=zip_le16(c+10);
        if (zip_le32(c)!=0x02014b50U || span>limit-at || !safe_name(name,len) ||
            zip_le16(c+34) || (zip_le16(c+8)&~0x806U) || (method && method!=8U) ||
            (zip_le16(c+40)&0xf000U)==0xa000U ||
            offset>data_limit || data_limit-offset<30U) return ONLINE_UPDATE_E_ARCHIVE;
        at+=span;
        const uint8_t *local=zip+offset;
        uint32_t header=30U+len+zip_le16(local+28);
        if (zip_le32(local)!=0x04034b50U || header>data_limit-offset ||
            zip_le16(local+26)!=len || memcmp(local+30,name,len) ||
            zip_le16(local+6)!=zip_le16(c+8) || zip_le16(local+8)!=method ||
            memcmp(local+14,c+16,12)) return ONLINE_UPDATE_E_ARCHIVE;
        member_t m={0};
        m.packed=zip_le32(c+20); m.size=zip_le32(c+24); m.crc=zip_le32(c+16);
        if (m.packed>data_limit-offset-header || m.size>MB_MULTITINI_CAPACITY ||
            m.size>MAX_TOTAL-total) return ONLINE_UPDATE_E_ARCHIVE;
        total+=m.size;
        m.data=local+header;
        m.deflated=method==8U;
        if (name[len-1]=='/') {
            if (m.size) return ONLINE_UPDATE_E_ARCHIVE;
            continue;
        }
        int sd=len>3 && !memcmp(name,"sd/",3);
        if (sd) { name+=3; len-=3; }
        if (len==sizeof(ONLINE_UPDATE_MULTI_FILE)-1U &&
            !memcmp(name,ONLINE_UPDATE_MULTI_FILE,len)) {
            unsigned bit=sd ? 2U : 1U;
            if ((firmware&bit) || m.size<MB_MANIFEST_SIZE) return ONLINE_UPDATE_E_ARCHIVE;
            strcpy(m.path,FW_PATH);
            if (firmware) bundle.duplicate=m;
            else fw=m;
            firmware|=bit;
            continue;
        }
        if (!sd || len<=10U || memcmp(name,"multitini/",10) ||
            bundle.count>=MAX_FILES-1U) return ONLINE_UPDATE_E_ARCHIVE;
        memcpy(m.path,"0:/",3);
        memcpy(m.path+3,name,len);
        char key[MAX_PATH_BYTES], other[MAX_PATH_BYTES];
        lower_path(key,m.path);
        for (unsigned k=0; k<bundle.count; ++k) {
            lower_path(other,bundle.files[k].path);
            if (!strcmp(key,other)) return ONLINE_UPDATE_E_ARCHIVE;
        }
        bundle.files[bundle.count++]=m;
    }
    if (!firmware || !bundle.count || at!=limit) return ONLINE_UPDATE_E_ARCHIVE;
    bundle.files[bundle.count++]=fw;
    return 0;
}

static int io_error(online_update_snapshot_t *s, FRESULT fr, int error)
{
    s->fatfs_result=(int)fr;
    return error;
}

static void temp_names(unsigned i, char part[40], char backup[24])
{
    if (i+1==bundle.count) strcpy(part,FW_PATH ".part");
    else (void)snprintf(part,40,"0:/MTU%04u.part",i);
    (void)snprintf(backup,24,"0:/MTU%04u.bak",i);
}

static int parents(char *path, online_update_snapshot_t *s)
{
    for (char *p=path+3; *p; ++p) {
        if (*p!='/') continue;
        *p=0;
        FILINFO info;
        FRESULT fr=f_stat(path,&info);
        if (fr==FR_NO_FILE) fr=f_mkdir(path);
        else if (fr==FR_OK && !(info.fattrib&AM_DIR)) fr=FR_EXIST;
        *p='/';
        if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_STORAGE);
    }
    return 0;
}

/* Release notes in media directories can change. Disks, cartridges, saves,
 * settings and user-supplied ROMs stay in place even on a name collision. */
static int keep_existing(const char *path)
{
    char key[MAX_PATH_BYTES];
    lower_path(key,path);
    const char *name=strrchr(key,'/')+1;
    if (!strcmp(path,FW_PATH) || !strcmp(name,"readme.txt")) return 0;
    if (!strcmp(key,"0:/multitini/cores/apple-iigs/roms/hdd.rom")) return 0;
    if (strstr(key,"/media/") || strstr(key,"/saves/") || strstr(key,"/roms/") ||
        strstr(key,"/settings/")) return 1;
    /* Only the release owns core binaries and their descriptors. Treat
     * an unfamiliar file already on the card as user data. */
    const char *ext=strrchr(name,'.');
    return strcmp(name,"core.cfg") && (!ext || strcmp(ext,".bin"));
}

int update_check_firmware_root(online_update_snapshot_t *s)
{
    static const char *const names[]={"0:/FIRMWARE.BIN","0:/FIRMWARE-APPLETINI.BIN",FW_PATH};
    FILINFO info;
    for (unsigned i=0;i<sizeof names/sizeof names[0];++i) {
        FRESULT fr=f_stat(names[i],&info);
        if (fr==FR_OK) return ONLINE_UPDATE_E_CONFLICT;
        if (fr!=FR_NO_FILE) return io_error(s,fr,ONLINE_UPDATE_E_STORAGE);
    }
    return 0;
}

static int present(const char *path)
{
    FILINFO info;
    FRESULT fr = f_stat(path, &info);
    if (fr == FR_NO_FILE || fr == FR_NO_PATH) return 0;
    return fr == FR_OK && !(info.fattrib & AM_DIR) ? 1 : -1;
}

static uint32_t record_crc(const record_t *r)
{
    return crc32_finish(crc32_update(crc32_init(), (const uint8_t *)&r->count,
                                      sizeof(*r) - sizeof(r->crc)));
}

static int reserve_names(online_update_snapshot_t *s)
{
    record_t *r = &bundle.record;
    memset(r, 0, sizeof(*r));
    r->count = bundle.count;
    for (unsigned i = STAGE; i <= COMPLETE; ++i)
        if (present(records[i])) return ONLINE_UPDATE_E_CONFLICT;
    for (unsigned i = 0; i < bundle.count; ++i) {
        char part[40], backup[24];
        member_t *m = &bundle.files[i];
        entry_t *entry = &r->entries[i];
        temp_names(i, part, backup);
        int exists = present(m->path);
        if (exists < 0 || present(part) || present(backup)) return ONLINE_UPDATE_E_CONFLICT;
        entry->original = m->original = exists;
        entry->skip = m->skip = exists && keep_existing(m->path);
        entry->size = m->size;
        entry->crc = m->crc;
        strcpy(entry->path, m->path);
    }
    r->crc = record_crc(r);
    FRESULT fr = f_open(&bundle.file, records[STAGE], FA_CREATE_NEW | FA_WRITE);
    if (fr != FR_OK) return io_error(s, fr, ONLINE_UPDATE_E_STORAGE);
    bundle.recorded = bundle.open = 1;
    UINT n;
    fr = f_write(&bundle.file, r, sizeof(*r), &n);
    if (fr != FR_OK || n != sizeof(*r)) return io_error(s, fr, ONLINE_UPDATE_E_WRITE);
    fr = f_sync(&bundle.file);
    if (fr != FR_OK) return io_error(s, fr, ONLINE_UPDATE_E_SYNC);
    fr = f_close(&bundle.file);
    if (fr != FR_OK) return io_error(s, fr, ONLINE_UPDATE_E_STORAGE);
    bundle.open = 0;
    return 0;
}

static FRESULT advance(unsigned phase)
{
    FRESULT fr = f_rename(records[bundle.phase], records[phase]);
    if (fr == FR_OK) bundle.phase = phase;
    return fr;
}

int update_bundle_begin(const uint8_t *zip, uint32_t size, uint8_t require_b1,
                        online_update_snapshot_t *s)
{
    memset(&bundle,0,sizeof bundle);
    bundle.require_b1=require_b1;
    int rc=parse_zip(zip,size);
    if (rc) return rc;
    rc=update_check_firmware_root(s);
    if (rc) return rc;
    const member_t *fw=&bundle.files[bundle.count-1U];
    if (bundle.duplicate.data && (bundle.duplicate.size!=fw->size ||
        bundle.duplicate.crc!=fw->crc)) return ONLINE_UPDATE_E_ARCHIVE;
    s->received=0; s->total=0;
    for (unsigned i=0; i<bundle.count; ++i) s->total+=bundle.files[i].size;
    return reserve_names(s);
}

static int firmware_read(void *context, uint32_t offset, void *out, uint32_t length)
{
    memcpy(out,(const uint8_t *)context+offset,length);
    return 0;
}

static int prepare_member(online_update_snapshot_t *s)
{
    member_t *m=&bundle.files[bundle.index];
    char part[40],backup[24];
    FRESULT fr;
    temp_names(bundle.index,part,backup);
    (void)snprintf(s->detail,sizeof s->detail,"SD file %u of %u  %.60s",
                   bundle.index+1U,bundle.count,m->path+3);
    int rc=unpack(m,&bundle.bytes);
    if (rc) return rc;
    if (bundle.index+1U==bundle.count) {
        if (bundle.duplicate.data) {
            uint8_t *copy=NULL;
            rc=unpack(&bundle.duplicate,&copy);
            if (!rc && memcmp(copy,bundle.bytes,m->size)) rc=ONLINE_UPDATE_E_ARCHIVE;
            free(copy);
            if (rc) return rc;
        }
        mb_reader_t reader={bundle.bytes,firmware_read,m->size};
        char linked[ONLINE_UPDATE_VERSION_BYTES];
        s->validation_result=mb_multitini_update_validate(&reader,bundle.require_b1,linked,sizeof linked);
        if (s->validation_result!=MB_OK) return ONLINE_UPDATE_E_IMAGE;
        if (strcmp(linked,s->latest_m)) return ONLINE_UPDATE_E_VERSION;
    }
    rc=parents(m->path,s);
    if (rc) return rc;
    if (m->skip) {
        s->received += m->size;
        free(bundle.bytes); bundle.bytes = NULL;
        ++bundle.index;
        return 0;
    }
    fr=f_open(&bundle.file,part,FA_CREATE_NEW|FA_WRITE|FA_READ);
    if (fr!=FR_OK) return io_error(s,fr,fr==FR_EXIST?ONLINE_UPDATE_E_CONFLICT:ONLINE_UPDATE_E_STORAGE);
    bundle.open=m->staged=1;
    bundle.offset=0; bundle.reading=0;
    return 0;
}

static void cleanup_error(online_update_snapshot_t *s, FRESULT fr)
{
    if (!s->cleanup_result) s->cleanup_result=(int)fr;
}

/* Only files created here can be removed. If a rollback rename fails,
 * leave the previous file in its backup and retry on the next poll. */
int update_bundle_abort(online_update_snapshot_t *s)
{
    free(bundle.bytes); bundle.bytes=NULL;
    if (bundle.open) {
        FRESULT fr=f_close(&bundle.file);
        if (fr!=FR_OK && fr!=FR_INVALID_OBJECT) {
            cleanup_error(s,fr);
            return ONLINE_UPDATE_E_CLEANUP;
        }
        bundle.open=0;
    }
    if (bundle.recorded && bundle.phase == FIRMWARE) {
        /* Before removing the staged firmware, make rollback explicit. */
        if (present(FW_PATH ".part") != 1 || present(FW_PATH) || advance(PUBLISH) != FR_OK)
            return ONLINE_UPDATE_E_CLEANUP;
    }
    int failed=0;
    for (unsigned i=bundle.count; i--;) {
        member_t *m=&bundle.files[i];
        char part[40],backup[24];
        temp_names(i,part,backup);
        if (m->published) {
            FRESULT fr=f_rename(m->path,part);
            if (fr!=FR_OK) { cleanup_error(s,fr); failed=1; continue; }
            m->published=0; m->staged=1;
        }
        if (m->saved) {
            FRESULT fr=f_rename(backup,m->path);
            if (fr!=FR_OK) { cleanup_error(s,fr); failed=1; continue; }
            m->saved=0;
        }
        if (m->staged) {
            FRESULT fr=f_unlink(part);
            if (fr!=FR_OK && fr!=FR_NO_FILE) { cleanup_error(s,fr); failed=1; continue; }
            m->staged=0;
        }
    }
    if (!failed && bundle.recorded) {
        FRESULT fr = f_unlink(records[bundle.phase]);
        if (fr != FR_OK && fr != FR_NO_FILE) { cleanup_error(s, fr); failed = 1; }
        else bundle.recorded = 0;
    }
    if (!failed) bundle.count=0;
    return failed ? ONLINE_UPDATE_E_CLEANUP : 0;
}

static int finish_cleanup(online_update_snapshot_t *s)
{
    for (unsigned i = 0; i < bundle.count; ++i) {
        if (!bundle.files[i].original || bundle.files[i].skip) continue;
        char part[40], backup[24];
        temp_names(i, part, backup);
        FRESULT fr = f_unlink(backup);
        if (fr != FR_OK && fr != FR_NO_FILE) { cleanup_error(s, fr); return -1; }
    }
    FRESULT fr = f_unlink(records[COMPLETE]);
    if (fr != FR_OK) { cleanup_error(s, fr); return -1; }
    bundle.count = bundle.recorded = 0;
    return 0;
}

static int publish(online_update_snapshot_t *s)
{
    int rc=update_check_firmware_root(s);
    if (rc) return rc;
    FRESULT fr = advance(PUBLISH);
    if (fr != FR_OK) return io_error(s, fr, ONLINE_UPDATE_E_RENAME);
    /* All data has passed readback. Rename only, with firmware last. */
    for (unsigned i=0; i<bundle.count; ++i) {
        member_t *m=&bundle.files[i];
        if (m->skip) continue;
        char part[40],backup[24];
        temp_names(i,part,backup);
        if (present(m->path) != m->original) return ONLINE_UPDATE_E_CONFLICT;
        if (m->original) {
            fr=f_rename(m->path,backup);
            if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_RENAME);
            m->saved=1;
        }
        if (i + 1 == bundle.count) {
            fr = advance(FIRMWARE);
            if (fr != FR_OK) return io_error(s, fr, ONLINE_UPDATE_E_RENAME);
        }
        fr=f_rename(part,m->path);
        if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_RENAME);
        m->published=1; m->staged=0;
    }
    fr = advance(COMPLETE);
    if (fr != FR_OK) cleanup_error(s, fr);
    else (void)finish_cleanup(s);
    return 1;
}

static int load_record(unsigned phase)
{
    record_t *r = &bundle.record;
    FIL file;
    UINT n;
    if (f_open(&file, records[phase], FA_READ) != FR_OK) return -1;
    int bad = f_size(&file) != sizeof(*r) ||
              f_read(&file, r, sizeof(*r), &n) != FR_OK || n != sizeof(*r);
    if (f_close(&file) != FR_OK || bad || r->crc != record_crc(r) ||
        r->count < 2 || r->count > MAX_FILES) return -1;
    for (unsigned i = 0; i < r->count; ++i) {
        const entry_t *e = &r->entries[i];
        member_t *m = &bundle.files[i];
        if (!memchr(e->path, 0, sizeof(e->path)) || e->original > 1 ||
            e->size > MB_MULTITINI_CAPACITY) return -1;
        if (i + 1 == r->count) {
            if (strcmp(e->path, FW_PATH) || e->original || e->skip) return -1;
        } else if (strncmp(e->path, "0:/multitini/", 13) ||
                   !safe_name((const uint8_t *)e->path + 3, strlen(e->path) - 3U) ||
                   e->skip != (e->original && keep_existing(e->path))) return -1;
        strcpy(m->path, e->path);
        m->size = e->size;
        m->crc = e->crc;
        m->original = e->original;
        m->skip = e->skip;
    }
    bundle.phase = phase;
    bundle.count = r->count;
    bundle.recorded = 1;
    return 0;
}

static int read_firmware_file(void *ctx, uint32_t offset, void *out, uint32_t length)
{
    FIL *file = ctx;
    UINT got;
    return f_lseek(file, offset) != FR_OK || f_read(file, out, length, &got) != FR_OK ||
           got != length;
}

static int firmware_matches(const char *path, const member_t *m)
{
    FIL file;
    if (f_open(&file, path, FA_READ) != FR_OK) return 0;
    mb_reader_t reader = { &file, read_firmware_file, m->size };
    mb_image_t image;
    int ok = f_size(&file) == m->size &&
             mb_image_validate(&reader, MB_PRODUCT_MULTITINI, 0, &image) == MB_OK &&
             image.version == 2 && image.image_crc32 == m->crc;
    return f_close(&file) == FR_OK && ok;
}

/* Re-read only on restart. A matching length alone cannot identify a file. */
static int matches(const char *path, const member_t *m)
{
    FIL file;
    if (f_open(&file, path, FA_READ) != FR_OK) return 0;
    uint32_t crc = crc32_init();
    int ok = f_size(&file) == m->size;
    for (uint32_t left = m->size; ok && left; ) {
        UINT n = left > BLOCK_BYTES ? BLOCK_BYTES : left, got;
        ok = f_read(&file, bundle.block, n, &got) == FR_OK && got == n;
        if (ok) crc = crc32_update(crc, bundle.block, n);
        left -= n;
    }
    return f_close(&file) == FR_OK && ok && crc32_finish(crc) == m->crc;
}

int update_bundle_recover(const mb_flash_t *flash, int require_b1)
{
    int phase = -1;
    online_update_snapshot_t status = {0};
    for (unsigned i = STAGE; i <= COMPLETE; ++i) {
        int found = present(records[i]);
        if (found < 0 || (found && phase >= 0)) return -1;
        if (found) phase = (int)i;
    }
    if (phase < 0) return 0;
    memset(&bundle, 0, sizeof(bundle));
    if (load_record(phase)) return -1;
    member_t *fw = &bundle.files[bundle.count - 1U];

    /* A remaining firmware part proves that the final rename did not run.
     * Ignore any older .OK in that case, even on a matching live slot. */
    if (phase >= FIRMWARE && !present(FW_PATH ".part")) {
        int pending = present(FW_PATH);
        if (pending < 0) return -1;
        if (pending) {
            if (!firmware_matches(FW_PATH, fw)) return -1;
        } else if (!firmware_matches(FW_DONE, fw) || !flash ||
                   !mb_slot_current(flash, MB_PRODUCT_MULTITINI, fw->size, fw->crc, require_b1)) {
            return -1;
        }
        for (unsigned i = 0; i + 1 < bundle.count; ++i) {
            member_t *m = &bundle.files[i];
            if (!m->skip && !matches(m->path, m)) return -1;
        }
        if (phase != COMPLETE && advance(COMPLETE) != FR_OK) return -1;
        return finish_cleanup(&status);
    }
    if (phase == COMPLETE) return -1;
    /* Rebuild the same rollback flags used on a normal staging error.
     * A second interruption during rollback must also be recoverable. */
    for (unsigned i = 0; i < bundle.count; ++i) {
        member_t *m = &bundle.files[i];
        if (m->skip) continue;
        char part[40], backup[24];
        temp_names(i, part, backup);
        int staged = present(part), saved = present(backup), dest = present(m->path);
        if (staged < 0 || saved < 0 || dest < 0 || (saved && (!m->original || phase == STAGE)))
            return -1;
        if (dest && (saved || !m->original)) {
            if (staged || phase == STAGE || m == fw || !matches(m->path, m)) return -1;
            m->published = 1;
        } else if (m->original && !saved && !dest) return -1;
        m->saved = saved;
        m->staged = staged;
    }
    return update_bundle_abort(&status);
}

int update_bundle_step(online_update_snapshot_t *s)
{
    if (bundle.index==bundle.count) return publish(s);
    if (!bundle.open) return prepare_member(s);
    member_t *m=&bundle.files[bundle.index];
    UINT n=m->size-bundle.offset, done=0;
    if (n>BLOCK_BYTES) n=BLOCK_BYTES;
    FRESULT fr;
    if (!bundle.reading) {
        if (n) {
            fr=f_write(&bundle.file,bundle.bytes+bundle.offset,n,&done);
            ++s->sd_writes;
            if (fr!=FR_OK || done!=n) return io_error(s,fr,ONLINE_UPDATE_E_WRITE);
            bundle.offset+=n;
            s->received+=n;
            return 0;
        }
        fr=f_sync(&bundle.file);
        if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_SYNC);
        fr=f_lseek(&bundle.file,0);
        if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_STORAGE);
        bundle.offset=0; bundle.reading=1;
        return 0;
    }
    if (n) {
        fr=f_read(&bundle.file,bundle.block,n,&done);
        if (fr!=FR_OK || done!=n || memcmp(bundle.block,bundle.bytes+bundle.offset,n))
            return io_error(s,fr,ONLINE_UPDATE_E_STORAGE);
        bundle.offset+=n;
        return 0;
    }
    fr=f_close(&bundle.file);
    if (fr==FR_OK || fr==FR_INVALID_OBJECT) bundle.open=0;
    if (fr!=FR_OK) return io_error(s,fr,ONLINE_UPDATE_E_CLOSE);
    free(bundle.bytes); bundle.bytes=NULL;
    ++bundle.index;
    return 0;
}

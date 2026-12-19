#ifndef SD_ENTRY_H
#define SD_ENTRY_H

#include "ff.h"

/* FAT dir_ptr points into a window owned by this mount. Save its
 * offset before closing a temporary handle or changing mounts. */
typedef struct {
    LBA_t volume, directory;
    DWORD offset;
    BYTE drive, type;
} sd_entry_t;

static inline sd_entry_t sd_entry(const FIL *file)
{
    const FATFS *fs = file->obj.fs;
    sd_entry_t key = {.drive = fs->pdrv, .volume = fs->volbase, .type = fs->fs_type};
#if FF_FS_EXFAT
    if (fs->fs_type == FS_EXFAT) {
        key.directory = file->obj.c_scl;
        key.offset = file->obj.c_ofs;
        return key;
    }
#endif
    key.directory = file->dir_sect;
    key.offset = (DWORD)(file->dir_ptr - fs->win);
    return key;
}

static inline int sd_same_entry(sd_entry_t a, sd_entry_t b)
{
    return a.type && a.type == b.type && a.drive == b.drive && a.volume == b.volume &&
           a.directory == b.directory && a.offset == b.offset;
}

static inline int sd_lookup_entry(const char *path, sd_entry_t *key)
{
    FIL file;
    if (f_open(&file, path, FA_READ) != FR_OK) return -1;
    *key = sd_entry(&file);
    return f_close(&file) == FR_OK ? 0 : -1;
}

#endif

#ifndef APPLETINI_SD_VOLUME_H
#define APPLETINI_SD_VOLUME_H

#include "ff.h"

int sd_volume_local(void);
int sd_volume_mounted(void);
FRESULT sd_volume_mount(void);
void sd_volume_suspend(void);
void sd_volume_resume(void);

/* Image positions 0..1 are D1 and D2. Positions 2..9 are SP1..SP8. */
#define SD_SP_FIRST 2U
#define SD_IMAGE_COUNT 10U
const FIL *smartport_open_image(unsigned index, const char **path);
const char *disk2_open_path(unsigned drive);
int sd_image_busy(unsigned position, const FIL *candidate);
int sd_check_images(const char *const paths[SD_IMAGE_COUNT], unsigned *first, unsigned *second);

#endif

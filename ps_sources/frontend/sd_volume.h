#ifndef APPLETINI_SD_VOLUME_H
#define APPLETINI_SD_VOLUME_H

#include "ff.h"

int sd_volume_local(void);
int sd_volume_mounted(void);
FRESULT sd_volume_mount(void);
void sd_volume_suspend(void);
void sd_volume_resume(void);

#endif

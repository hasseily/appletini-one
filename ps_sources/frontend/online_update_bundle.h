#ifndef ONLINE_UPDATE_BUNDLE_H
#define ONLINE_UPDATE_BUNDLE_H

#include "online_update_core.h"
#include "../lib/multiboot.h"

/* Run at startup on the local SD volume before allowing new updates. */
int update_bundle_recover(const mb_flash_t *flash, int require_b1);

/* Golden processes every firmware candidate in the SD root on reboot. */
int update_check_firmware_root(online_update_snapshot_t *status);

/* The caller owns the authenticated ZIP until completion or abort. */
int update_bundle_begin(const uint8_t *zip, uint32_t size, uint8_t require_b1,
                        online_update_snapshot_t *status);
/* Zero pending, one installed on SD, negative failure. */
int update_bundle_step(online_update_snapshot_t *status);
int update_bundle_abort(online_update_snapshot_t *status);

#endif

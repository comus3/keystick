/* hidlink: the raw-HID link to the board's config interface.
 *
 * Other programs may stream on the same hidraw node (a lighting daemon, the vendor's web
 * configurator). Every opener receives every reply, so replies are matched on their two-byte
 * echo and anything else is dropped. One request in flight, a gap between requests: the firmware
 * queues reports and must never be flooded. */
#ifndef KS_HIDLINK_H
#define KS_HIDLINK_H

#include <stdbool.h>
#include <stddef.h>

#include "board.h"

#define KS_VID 0x3434U
#define KS_PID_CABLE 0x0EA0U
#define KS_PID_DONGLE 0xD030U

/* The board's config hidraw node under a sysfs class directory ("/sys/class/hidraw"). */
bool ks_hid_find(const char *sysfs_root, char *path, size_t len);
/* A ks_link_open_fn (ctx unused): NULL when the board is not on the cable. */
struct ks_link *ks_hid_open(void *ctx);

#endif

#include "hidlink.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define GAP_NS 20000000L    /* between two requests */
#define TIMEOUT_MS 500

struct hid_link {
    struct ks_link base;
    int fd;
};

/* One opener at a time in this process, so the gap is kept across links. */
static struct timespec last_request;

static long ms_since(const struct timespec *t)
{
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (long)(now.tv_sec - t->tv_sec) * 1000L + (now.tv_nsec - t->tv_nsec) / 1000000L;
}

static size_t slurp(const char *path, unsigned char *buf, size_t len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }
    ssize_t n = read(fd, buf, len);
    (void)close(fd);
    return n > 0 ? (size_t)n : 0;
}

/* hidraw2 before hidraw10. */
static int by_number(const struct dirent **a, const struct dirent **b)
{
    size_t la = strlen((*a)->d_name);
    size_t lb = strlen((*b)->d_name);
    return la != lb ? (la < lb ? -1 : 1) : strcmp((*a)->d_name, (*b)->d_name);
}

bool ks_hid_find(const char *sysfs_root, char *path, size_t len)
{
    static const unsigned char desc_prefix[] = {0x06, 0x60, 0xFF, 0x09, 0x61};
    char want[32];
    (void)snprintf(want, sizeof want, "%08X:%08X", KS_VID, KS_PID_CABLE);
    struct dirent **names = NULL;
    int n = scandir(sysfs_root, &names, NULL, by_number);
    bool found = false;
    for (int i = 0; i < n; i++) {
        if (!found && names[i]->d_name[0] != '.') {
            char file[512];
            unsigned char uevent[2048];
            unsigned char desc[16];
            int w = snprintf(file, sizeof file, "%s/%s/device/uevent", sysfs_root, names[i]->d_name);
            size_t un = w > 0 && (size_t)w < sizeof file ? slurp(file, uevent, sizeof uevent - 1) : 0;
            uevent[un] = '\0';
            for (size_t k = 0; k < un; k++) {
                uevent[k] = (unsigned char)toupper(uevent[k]);
            }
            w = snprintf(file, sizeof file, "%s/%s/device/report_descriptor", sysfs_root, names[i]->d_name);
            size_t dn = w > 0 && (size_t)w < sizeof file ? slurp(file, desc, sizeof desc) : 0;
            if (strstr((const char *)uevent, want) != NULL && dn >= sizeof desc_prefix &&
                memcmp(desc, desc_prefix, sizeof desc_prefix) == 0) {
                w = snprintf(path, len, "/dev/%s", names[i]->d_name);
                found = w > 0 && (size_t)w < len;
            }
        }
        free(names[i]);
    }
    free(names);
    return found;
}

static bool hid_request(struct ks_link *link, const uint8_t req[KS_REPORT_LEN], uint8_t reply[KS_REPORT_LEN],
                        char err[KS_BOARD_ERR])
{
    struct hid_link *h = (struct hid_link *)link;
    if (!ks_fw_allowed(req, KS_REPORT_LEN)) {
        (void)snprintf(err, KS_BOARD_ERR, "refused to send command %02x %02x", req[0], req[1]);
        return false;
    }
    long waited = ms_since(&last_request);
    if (waited >= 0 && waited * 1000000L < GAP_NS) {
        struct timespec gap = {0, GAP_NS - waited * 1000000L};
        (void)nanosleep(&gap, NULL);
    }
    uint8_t out[1 + KS_REPORT_LEN];
    out[0] = 0; /* report id */
    memcpy(out + 1, req, KS_REPORT_LEN);
    struct timespec start;
    (void)clock_gettime(CLOCK_MONOTONIC, &start);
    bool ok = false;
    if (write(h->fd, out, sizeof out) != (ssize_t)sizeof out) {
        (void)snprintf(err, KS_BOARD_ERR, "write to the keyboard failed: %s", strerror(errno));
    } else {
        for (;;) {
            long left = TIMEOUT_MS - ms_since(&start);
            struct pollfd p = {h->fd, POLLIN, 0};
            if (left <= 0 || poll(&p, 1, (int)left) <= 0) {
                (void)snprintf(err, KS_BOARD_ERR, "no reply from keyboard");
                break;
            }
            uint8_t in[64] = {0};
            ssize_t n = read(h->fd, in, sizeof in);
            if (n <= 0) {
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
                    continue;
                }
                (void)snprintf(err, KS_BOARD_ERR, "keyboard hidraw closed");
                break;
            }
            if (n >= 2 && in[0] == req[0] && in[1] == req[1]) {
                memcpy(reply, in, KS_REPORT_LEN); /* in[] is zeroed past what was read */
                ok = true;
                break;
            }
        }
    }
    (void)clock_gettime(CLOCK_MONOTONIC, &last_request);
    return ok;
}

static void hid_close(struct ks_link *link)
{
    struct hid_link *h = (struct hid_link *)link;
    (void)close(h->fd);
    free(h);
}

struct ks_link *ks_hid_open(void *ctx)
{
    (void)ctx;
    char path[64];
    if (!ks_hid_find("/sys/class/hidraw", path, sizeof path)) {
        return NULL;
    }
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    struct hid_link *h = calloc(1, sizeof *h);
    if (h == NULL) {
        (void)close(fd);
        return NULL;
    }
    h->base.request = hid_request;
    h->base.close = hid_close;
    h->fd = fd;
    return &h->base;
}

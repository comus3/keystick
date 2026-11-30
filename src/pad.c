#include "pad.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* evdev code of each enum ks_button; the four directions are the hat, not keys. */
static const int button_code[KS_BUTTONS] = {
    [KS_B_A] = BTN_SOUTH,     [KS_B_B] = BTN_EAST,    [KS_B_X] = BTN_NORTH,  [KS_B_Y] = BTN_WEST,
    [KS_B_LB] = BTN_TL,       [KS_B_RB] = BTN_TR,     [KS_B_BACK] = BTN_SELECT, [KS_B_START] = BTN_START,
    [KS_B_GUIDE] = BTN_MODE,  [KS_B_L3] = BTN_THUMBL, [KS_B_R3] = BTN_THUMBR,
    [KS_B_UP] = -1,           [KS_B_DOWN] = -1,       [KS_B_LEFT] = -1,      [KS_B_RIGHT] = -1,
};

enum { SLOT_ABS = 0, SLOT_KEY = ABS_CNT, SLOT_COUNT = ABS_CNT + KS_BUTTONS };

struct real_pad {
    struct ks_pad base;
    int fd;
    int last[SLOT_COUNT];
    bool sent[SLOT_COUNT];
};

/* lrint: halves go to the even neighbour, like the reference implementation did. */
int ks_pad_stick_value(double v)
{
    v = v < -1.0 ? -1.0 : v > 1.0 ? 1.0 : v;
    return (int)lrint(v * KS_PAD_STICK);
}

int ks_pad_trigger_value(double v)
{
    v = v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v;
    return (int)lrint(v * KS_PAD_TRIG);
}

static bool emit(int fd, unsigned type, unsigned code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    return write(fd, &ev, sizeof ev) == (ssize_t)sizeof ev;
}

/* Only changes are written. */
static bool put(struct real_pad *p, int slot, unsigned type, unsigned code, int value)
{
    if (p->sent[slot] && p->last[slot] == value) {
        return false;
    }
    if (emit(p->fd, type, code, value)) {
        p->sent[slot] = true;
        p->last[slot] = value;
    }
    return true;
}

static void pad_send(struct ks_pad *pad, const struct ks_state *st)
{
    struct real_pad *p = (struct real_pad *)pad;
    bool changed = false;
    changed |= put(p, SLOT_ABS + ABS_X, EV_ABS, ABS_X, ks_pad_stick_value(st->lx));
    changed |= put(p, SLOT_ABS + ABS_Y, EV_ABS, ABS_Y, ks_pad_stick_value(st->ly));
    changed |= put(p, SLOT_ABS + ABS_RX, EV_ABS, ABS_RX, ks_pad_stick_value(st->rx));
    changed |= put(p, SLOT_ABS + ABS_RY, EV_ABS, ABS_RY, ks_pad_stick_value(st->ry));
    changed |= put(p, SLOT_ABS + ABS_Z, EV_ABS, ABS_Z, ks_pad_trigger_value(st->lt));
    changed |= put(p, SLOT_ABS + ABS_RZ, EV_ABS, ABS_RZ, ks_pad_trigger_value(st->rt));
    for (int b = 0; b < KS_BUTTONS; b++) {
        if (button_code[b] >= 0) {
            int down = (st->buttons >> b) & 1U ? 1 : 0;
            changed |= put(p, SLOT_KEY + b, EV_KEY, (unsigned)button_code[b], down);
        }
    }
    int right = (st->buttons >> KS_B_RIGHT) & 1U ? 1 : 0;
    int left = (st->buttons >> KS_B_LEFT) & 1U ? 1 : 0;
    int down = (st->buttons >> KS_B_DOWN) & 1U ? 1 : 0;
    int up = (st->buttons >> KS_B_UP) & 1U ? 1 : 0;
    changed |= put(p, SLOT_ABS + ABS_HAT0X, EV_ABS, ABS_HAT0X, right - left);
    changed |= put(p, SLOT_ABS + ABS_HAT0Y, EV_ABS, ABS_HAT0Y, down - up);
    if (changed) {
        (void)emit(p->fd, EV_SYN, SYN_REPORT, 0);
    }
}

static void pad_close(struct ks_pad *pad)
{
    struct real_pad *p = (struct real_pad *)pad;
    (void)ioctl(p->fd, UI_DEV_DESTROY);
    (void)close(p->fd);
    free(p);
}

static bool abs_setup(int fd, unsigned code, int min, int max, int fuzz, int flat)
{
    struct uinput_abs_setup a;
    memset(&a, 0, sizeof a);
    a.code = (unsigned short)code;
    a.absinfo.minimum = min;
    a.absinfo.maximum = max;
    a.absinfo.fuzz = fuzz;
    a.absinfo.flat = flat;
    return ioctl(fd, UI_SET_ABSBIT, code) == 0 && ioctl(fd, UI_ABS_SETUP, &a) == 0;
}

static bool describe(int fd)
{
    static const unsigned sticks[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY};
    static const unsigned trigs[] = {ABS_Z, ABS_RZ};
    static const unsigned hats[] = {ABS_HAT0X, ABS_HAT0Y};
    bool ok = ioctl(fd, UI_SET_EVBIT, EV_KEY) == 0 && ioctl(fd, UI_SET_EVBIT, EV_ABS) == 0;
    for (int b = 0; ok && b < KS_BUTTONS; b++) {
        if (button_code[b] >= 0) {
            ok = ioctl(fd, UI_SET_KEYBIT, button_code[b]) == 0;
        }
    }
    for (size_t i = 0; ok && i < 4; i++) {
        ok = abs_setup(fd, sticks[i], -32768, KS_PAD_STICK, 16, 128);
    }
    for (size_t i = 0; ok && i < 2; i++) {
        ok = abs_setup(fd, trigs[i], 0, KS_PAD_TRIG, 0, 0);
    }
    for (size_t i = 0; ok && i < 2; i++) {
        ok = abs_setup(fd, hats[i], -1, 1, 0, 0);
    }
    if (ok) {
        struct uinput_setup s;
        memset(&s, 0, sizeof s);
        s.id.bustype = BUS_USB;
        s.id.vendor = KS_PAD_VENDOR;
        s.id.product = KS_PAD_PRODUCT;
        s.id.version = KS_PAD_VERSION;
        (void)snprintf(s.name, sizeof s.name, "%s", KS_PAD_NAME);
        ok = ioctl(fd, UI_SET_PHYS, KS_PAD_PHYS) == 0 && ioctl(fd, UI_DEV_SETUP, &s) == 0 &&
             ioctl(fd, UI_DEV_CREATE) == 0;
    }
    return ok;
}

struct ks_pad *ks_pad_open(char *err, size_t errlen)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        (void)snprintf(err, errlen, "/dev/uinput: %s", strerror(errno));
        return NULL;
    }
    struct real_pad *p = calloc(1, sizeof *p);
    if (p == NULL || !describe(fd)) {
        (void)snprintf(err, errlen, "uinput setup: %s", p == NULL ? "out of memory" : strerror(errno));
        (void)close(fd);
        free(p);
        return NULL;
    }
    p->base.send = pad_send;
    p->base.close = pad_close;
    p->fd = fd;
    return &p->base;
}

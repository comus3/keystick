/* source: finding and reading the board's own input nodes (joystick axes, keyboard keys).
 * They are never grabbed: the keyboard keeps typing for everybody else. */
#ifndef KS_SOURCE_H
#define KS_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include "mixer.h"

struct ks_devs {
    int joy_fd; /* -1 = none */
    int kbd_fd; /* -1 = none (buttons from keys will not work) */
    char joy_path[64];
    char kbd_path[64];
};

struct ks_usb_id {
    unsigned vendor;
    unsigned product;
};

/* evdev key code -> index in ks_keymap, or -1. Pure. */
int ks_key_from_evdev(unsigned code);
/* evdev ABS_* code -> board axis, or -1. Pure. */
int ks_axis_from_evdev(unsigned code);

/* The joystick and keyboard nodes of the first board present (boards in order of preference;
 * NULL = cable, then the 2.4 GHz dongle, which carries the same joystick). false = no joystick. */
bool ks_source_find(const struct ks_usb_id *boards, size_t count, struct ks_devs *out);
void ks_source_close(struct ks_devs *devs);

/* One thing read from a node. */
struct ks_input {
    enum { KS_IN_AXIS, KS_IN_KEY } kind;
    int index; /* enum ks_axis, or key index */
    int value; /* axis value, or 1 = down / 0 = up */
};

/* Reads what is waiting on a node into out (at most max). -1 = the node is gone. */
int ks_source_read(int fd, bool joystick, struct ks_input *out, int max);

#endif

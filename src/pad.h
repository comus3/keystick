/* pad: the virtual Xbox 360 controller (uinput) games see. */
#ifndef KS_PAD_H
#define KS_PAD_H

#include <stddef.h>

#include "mixer.h"

#define KS_PAD_NAME "Microsoft X-Box 360 pad"
#define KS_PAD_PHYS "keystick/virtual"
#define KS_PAD_VENDOR 0x045E
#define KS_PAD_PRODUCT 0x028E
#define KS_PAD_VERSION 0x0110
#define KS_PAD_STICK 32767
#define KS_PAD_TRIG 255

struct ks_pad {
    void (*send)(struct ks_pad *pad, const struct ks_state *st);
    void (*close)(struct ks_pad *pad);
};

/* Integer values a state becomes on the wire (also what the tests check). Pure. */
int ks_pad_stick_value(double v);
int ks_pad_trigger_value(double v);

/* The real one. NULL with a reason when /dev/uinput cannot be used. */
struct ks_pad *ks_pad_open(char *err, size_t errlen);

#endif

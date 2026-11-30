/* mixer: board joystick axes + key states -> controller state. Pure. */
#ifndef KS_MIXER_H
#define KS_MIXER_H

#include <stdbool.h>
#include <stdint.h>

#include "preset.h"

enum ks_axis { KS_AX_X, KS_AX_Y, KS_AX_Z, KS_AX_RX, KS_AX_RY, KS_AX_RZ, KS_AXES };

/* What the virtual controller shows: sticks -1..1, triggers 0..1, one bit per enum ks_button. */
struct ks_state {
    double lx, ly, rx, ry;
    double lt, rt;
    uint32_t buttons;
};

struct ks_mixer {
    struct ks_preset preset;
    int src[KS_AXES];
    bool key_down[KS_MAX_KEYS]; /* keys currently down (buttons only) */
    struct ks_slew slew;
};

void ks_mixer_init(struct ks_mixer *m, const struct ks_preset *preset);
void ks_mixer_set_axis(struct ks_mixer *m, enum ks_axis axis, int value);
void ks_mixer_set_key(struct ks_mixer *m, int key, bool down);
struct ks_state ks_mixer_state(struct ks_mixer *m, double t);
/* Everything released (also forgets the steering rate limit's position). */
struct ks_state ks_mixer_neutral(struct ks_mixer *m);

#endif

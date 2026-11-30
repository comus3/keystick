/* shape: response shaping of one analog direction (dead zone, early saturation, curve)
 * and the optional rate limit for steering. Pure. */
#ifndef KS_SHAPE_H
#define KS_SHAPE_H

#include <stdbool.h>

struct ks_shape {
    double deadzone; /* travel fraction ignored at the top of the key */
    double full_at;  /* travel fraction that already gives 100 % */
    double gamma;    /* > 1 = finer control near the top, < 1 = more aggressive */
};

#define KS_SHAPE_DEFAULT ((struct ks_shape){0.04, 0.92, 1.0})

/* false with a reason when the values make no curve. */
bool ks_shape_valid(const struct ks_shape *s, const char **why);
/* Travel fraction 0..1 -> output 0..1. */
double ks_shape_apply(const struct ks_shape *s, double x);

/* At most per_sec of full scale per second (0 = off). */
struct ks_slew {
    double per_sec;
    double value;
    double last;
    bool started;
};

void ks_slew_init(struct ks_slew *s, double per_sec);
double ks_slew_step(struct ks_slew *s, double target, double t);

#endif

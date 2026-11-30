#include "shape.h"

#include <math.h>
#include <stddef.h>

bool ks_shape_valid(const struct ks_shape *s, const char **why)
{
    const char *reason = NULL;
    if (!(s->deadzone >= 0.0 && s->deadzone < s->full_at && s->full_at <= 1.0)) {
        reason = "need 0 <= deadzone < full_at <= 1";
    } else if (!(s->gamma >= 0.2 && s->gamma <= 5.0)) {
        reason = "gamma out of range (0.2 .. 5)";
    }
    if (why != NULL) {
        *why = reason;
    }
    return reason == NULL;
}

double ks_shape_apply(const struct ks_shape *s, double x)
{
    if (x <= s->deadzone) {
        return 0.0;
    }
    if (x >= s->full_at) {
        return 1.0;
    }
    return pow((x - s->deadzone) / (s->full_at - s->deadzone), s->gamma);
}

void ks_slew_init(struct ks_slew *s, double per_sec)
{
    s->per_sec = per_sec;
    s->value = 0.0;
    s->last = 0.0;
    s->started = false;
}

double ks_slew_step(struct ks_slew *s, double target, double t)
{
    if (s->per_sec <= 0.0 || !s->started) {
        s->value = target;
    } else {
        double dt = t - s->last;
        double lim = s->per_sec * (dt > 0.0 ? dt : 0.0);
        double d = target - s->value;
        if (d > lim) {
            d = lim;
        } else if (d < -lim) {
            d = -lim;
        }
        s->value += d;
    }
    s->last = t;
    s->started = true;
    return s->value;
}

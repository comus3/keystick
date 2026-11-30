#include "mixer.h"

#include <string.h>

#define SRC_MAX 127.0

void ks_mixer_init(struct ks_mixer *m, const struct ks_preset *preset)
{
    memset(m, 0, sizeof *m);
    m->preset = *preset;
    ks_slew_init(&m->slew, preset->slew);
}

void ks_mixer_set_axis(struct ks_mixer *m, enum ks_axis axis, int value)
{
    if (axis < KS_AXES) {
        m->src[axis] = value < -127 ? -127 : value > 127 ? 127 : value;
    }
}

void ks_mixer_set_key(struct ks_mixer *m, int key, bool down)
{
    if (key >= 0 && key < KS_MAX_KEYS) {
        m->key_down[key] = down;
    }
}

/* One half of one board axis, shaped: which half carries which target. */
static double half(const struct ks_mixer *m, enum ks_target target)
{
    static const struct {
        enum ks_axis axis;
        int sign;
    } source[KS_TARGETS] = {
        [KS_T_LX_NEG] = {KS_AX_X, -1},  [KS_T_LX_POS] = {KS_AX_X, 1},  [KS_T_LY_NEG] = {KS_AX_Y, -1},
        [KS_T_LY_POS] = {KS_AX_Y, 1},   [KS_T_RX_NEG] = {KS_AX_RX, -1}, [KS_T_RX_POS] = {KS_AX_RX, 1},
        [KS_T_RY_NEG] = {KS_AX_RY, -1}, [KS_T_RY_POS] = {KS_AX_RY, 1}, [KS_T_RT] = {KS_AX_Z, 1},
        [KS_T_LT] = {KS_AX_RZ, 1},
    };
    if (m->preset.analog_key[target] < 0) {
        return 0.0;
    }
    double v = m->src[source[target].axis] * source[target].sign / SRC_MAX;
    return v > 0.0 ? ks_shape_apply(&m->preset.shape[ks_target_group(target)], v) : 0.0;
}

struct ks_state ks_mixer_state(struct ks_mixer *m, double t)
{
    struct ks_state st;
    st.lx = ks_slew_step(&m->slew, half(m, KS_T_LX_POS) - half(m, KS_T_LX_NEG), t);
    st.ly = half(m, KS_T_LY_POS) - half(m, KS_T_LY_NEG);
    st.rx = half(m, KS_T_RX_POS) - half(m, KS_T_RX_NEG);
    st.ry = half(m, KS_T_RY_POS) - half(m, KS_T_RY_NEG);
    st.lt = half(m, KS_T_LT);
    st.rt = half(m, KS_T_RT);
    st.buttons = 0;
    for (int b = 0; b < KS_BUTTONS; b++) {
        int key = m->preset.button_key[b];
        if (key >= 0 && key < KS_MAX_KEYS && m->key_down[key]) {
            st.buttons |= UINT32_C(1) << b;
        }
    }
    return st;
}

/* Back to rest, forgetting what was held: once the keys type again the board never reports
 * their release on the joystick, so old values would come back with the next gate. */
struct ks_state ks_mixer_neutral(struct ks_mixer *m)
{
    struct ks_state st = {0};
    memset(m->src, 0, sizeof m->src);
    memset(m->key_down, 0, sizeof m->key_down);
    m->slew.value = 0.0;
    return st;
}

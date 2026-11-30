/* The same controller values as the original Python implementation, on its recorded answers
 * (tests/data/parity.txt, made by tools/gen_parity.py): 1200 steps over three presets, with
 * shaping curves, the steering rate limit, out-of-range axis values and buttons. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "mixer.h"
#include "pad.h"
#include "preset.h"

static uint32_t buttons_of(char *list)
{
    uint32_t bits = 0;
    char *save = NULL;
    if (strcmp(list, "-") == 0) {
        return 0;
    }
    for (char *w = strtok_r(list, ",", &save); w != NULL; w = strtok_r(NULL, ",", &save)) {
        for (int b = 0; b < KS_BUTTONS; b++) {
            if (strcmp(ks_button_names[b], w) == 0) {
                bits |= UINT32_C(1) << b;
            }
        }
    }
    return bits;
}

int main(void)
{
    const char *root = getenv("KEYSTICK_ROOT");
    char path[PATH_MAX];
    CHECK(root != NULL);
    (void)snprintf(path, sizeof path, "%s/tests/data/parity.txt", root != NULL ? root : ".");
    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    if (f == NULL) {
        return check_result("test_parity");
    }
    static struct ks_mixer m;
    char current[128] = "";
    char line[1024];
    int lines = 0;
    int wrong = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        char preset[128];
        char keys[512];
        char want_buttons[256];
        double t;
        int ax[KS_AXES];
        int want[6];
        int got = sscanf(line, "%127s %lf %d %d %d %d %d %d %511s => %d %d %d %d %d %d %255s", preset, &t, &ax[0],
                         &ax[1], &ax[2], &ax[3], &ax[4], &ax[5], keys, &want[0], &want[1], &want[2], &want[3],
                         &want[4], &want[5], want_buttons);
        CHECK(got == 16);
        if (got != 16) {
            break;
        }
        if (strcmp(preset, current) != 0) { /* a new preset: a new mixer */
            struct ks_preset p;
            char err[KS_ERR_LEN];
            (void)snprintf(current, sizeof current, "%s", preset);
            (void)snprintf(path, sizeof path, "%s/%s", root, preset);
            CHECK(ks_preset_load(path, &p, err));
            ks_mixer_init(&m, &p);
        }
        for (int a = 0; a < KS_AXES; a++) {
            ks_mixer_set_axis(&m, (enum ks_axis)a, ax[a]);
        }
        /* the line lists every key that is down */
        memset(m.key_down, 0, sizeof m.key_down);
        if (strcmp(keys, "-") != 0) {
            char *save = NULL;
            for (char *w = strtok_r(keys, ",", &save); w != NULL; w = strtok_r(NULL, ",", &save)) {
                CHECK(ks_key_index(w) >= 0);
                ks_mixer_set_key(&m, ks_key_index(w), true);
            }
        }
        struct ks_state st = ks_mixer_state(&m, t);
        int have[6] = {ks_pad_stick_value(st.lx), ks_pad_stick_value(st.ly), ks_pad_stick_value(st.rx),
                       ks_pad_stick_value(st.ry), ks_pad_trigger_value(st.lt), ks_pad_trigger_value(st.rt)};
        bool same = memcmp(have, want, sizeof have) == 0 && st.buttons == buttons_of(want_buttons);
        if (!same && wrong++ < 5) {
            (void)fprintf(stderr, "line %d: got %d %d %d %d %d %d\n  %s", lines + 1, have[0], have[1], have[2],
                          have[3], have[4], have[5], line);
        }
        CHECK(same);
        lines++;
    }
    (void)fclose(f);
    CHECK(lines == 1200);
    return check_result("test_parity");
}

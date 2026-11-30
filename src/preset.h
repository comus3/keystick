/* preset: which keys become which controller inputs. Pure apart from reading files.
 *
 *     name = "Driving"
 *     [analog]              # key -> lx- lx+ ly- ly+ rx- rx+ ry- ry+ lt rt   (ly- = stick up)
 *     a = "lx-"
 *     d = "lx+"
 *     w = "rt"
 *     s = "lt"
 *     [buttons]             # controller button -> key (stays a normal key as well)
 *     a = "space"
 *     [shape]               # defaults for every analog input
 *     deadzone = 0.04
 *     full_at = 0.92
 *     gamma = 1.0
 *     [shape.lx]            # per target override (lx covers lx- and lx+)
 *     gamma = 1.4
 *     [steer]
 *     slew = 0              # full-scale units per second for lx (0 = instant)
 *     [gate]
 *     mode = "always"       # "always" | "file": analog only while the file holds "1"
 *     file = ""
 */
#ifndef KS_PRESET_H
#define KS_PRESET_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#include "fw.h"
#include "shape.h"
#include "toml.h"

enum ks_target {
    KS_T_LX_NEG,
    KS_T_LX_POS,
    KS_T_LY_NEG,
    KS_T_LY_POS,
    KS_T_RX_NEG,
    KS_T_RX_POS,
    KS_T_RY_NEG,
    KS_T_RY_POS,
    KS_T_LT,
    KS_T_RT,
    KS_TARGETS,
};

enum ks_group { KS_G_LX, KS_G_LY, KS_G_RX, KS_G_RY, KS_G_LT, KS_G_RT, KS_GROUPS };

enum ks_button {
    KS_B_A,
    KS_B_B,
    KS_B_X,
    KS_B_Y,
    KS_B_LB,
    KS_B_RB,
    KS_B_BACK,
    KS_B_START,
    KS_B_GUIDE,
    KS_B_L3,
    KS_B_R3,
    KS_B_UP,
    KS_B_DOWN,
    KS_B_LEFT,
    KS_B_RIGHT,
    KS_BUTTONS,
};

enum ks_gate { KS_GATE_ALWAYS, KS_GATE_FILE };

struct ks_preset {
    char ident[64];
    char name[96];
    int analog_key[KS_TARGETS];  /* index in ks_keymap, or -1 */
    int button_key[KS_BUTTONS];  /* index in ks_keymap, or -1 */
    struct ks_shape shape[KS_GROUPS];
    double slew;
    enum ks_gate gate;
    char gate_file[PATH_MAX];
};

#define KS_ERR_LEN 256

extern const char *const ks_target_names[KS_TARGETS];
extern const char *const ks_button_names[KS_BUTTONS];

/* The group ("lx") a target ("lx-") belongs to. */
enum ks_group ks_target_group(enum ks_target t);
/* The firmware axis slot a target is carried on. Triggers sit on the positive halves of Z and
 * RZ so throttle and brake are independent axes (one signed axis could not hold both at once). */
enum ks_slot ks_target_slot(enum ks_target t);

bool ks_preset_parse(const char *ident, const struct toml_doc *doc, struct ks_preset *out,
                     char err[KS_ERR_LEN]);
bool ks_preset_load(const char *path, struct ks_preset *out, char err[KS_ERR_LEN]);

/* slots[key index] = firmware axis slot, or -1 for a key the preset leaves alone. */
void ks_preset_slots(const struct ks_preset *p, int slots[KS_MAX_KEYS]);

struct ks_bad_preset {
    char ident[64];
    char error[KS_ERR_LEN];
};
struct ks_preset_set {
    struct ks_preset *good; /* sorted by ident */
    size_t good_count;
    struct ks_bad_preset *bad;
    size_t bad_count;
};

/* Every *.toml of a directory. A missing directory gives an empty set. */
void ks_preset_load_all(const char *directory, struct ks_preset_set *set);
void ks_preset_set_free(struct ks_preset_set *set);
const struct ks_preset *ks_preset_find(const struct ks_preset_set *set, const char *ident);
const char *ks_preset_bad_reason(const struct ks_preset_set *set, const char *ident);

/* $VAR, ${VAR} and a leading ~ expanded like a shell would (unknown variables stay as written). */
void ks_expand_path(const char *in, char out[PATH_MAX]);

#endif

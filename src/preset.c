#include "preset.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const ks_target_names[KS_TARGETS] = {"lx-", "lx+", "ly-", "ly+", "rx-",
                                                 "rx+", "ry-", "ry+", "lt",  "rt"};
const char *const ks_button_names[KS_BUTTONS] = {"a",     "b",  "x",  "y",  "lb",   "rb",   "back", "start",
                                                 "guide", "l3", "r3", "up", "down", "left", "right"};
static const char *const group_names[KS_GROUPS] = {"lx", "ly", "rx", "ry", "lt", "rt"};

enum ks_group ks_target_group(enum ks_target t)
{
    switch (t) {
    case KS_T_LX_NEG:
    case KS_T_LX_POS:
        return KS_G_LX;
    case KS_T_LY_NEG:
    case KS_T_LY_POS:
        return KS_G_LY;
    case KS_T_RX_NEG:
    case KS_T_RX_POS:
        return KS_G_RX;
    case KS_T_RY_NEG:
    case KS_T_RY_POS:
        return KS_G_RY;
    case KS_T_LT:
        return KS_G_LT;
    case KS_T_RT:
    case KS_TARGETS:
        break;
    }
    return KS_G_RT;
}

enum ks_slot ks_target_slot(enum ks_target t)
{
    static const enum ks_slot slot[KS_TARGETS] = {
        [KS_T_LX_NEG] = KS_SLOT_X_NEG,   [KS_T_LX_POS] = KS_SLOT_X_POS,   [KS_T_LY_NEG] = KS_SLOT_Y_NEG,
        [KS_T_LY_POS] = KS_SLOT_Y_POS,   [KS_T_RX_NEG] = KS_SLOT_RX_NEG, [KS_T_RX_POS] = KS_SLOT_RX_POS,
        [KS_T_RY_NEG] = KS_SLOT_RY_NEG, [KS_T_RY_POS] = KS_SLOT_RY_POS, [KS_T_RT] = KS_SLOT_Z_POS,
        [KS_T_LT] = KS_SLOT_RZ_POS,
    };
    return t < KS_TARGETS ? slot[t] : KS_GC_MAX;
}

static int index_of(const char *const *names, int count, const char *name)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

/* Records why a preset is refused; the expression is false. */
#define BAD(err, ...) ((void)snprintf((err), KS_ERR_LEN, __VA_ARGS__), false)

void ks_expand_path(const char *in, char out[PATH_MAX])
{
    size_t n = 0;
    const char *p = in;
    out[0] = '\0';
    if (p[0] == '~' && (p[1] == '/' || p[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home != NULL) {
            int w = snprintf(out, PATH_MAX, "%s", home);
            if (w < 0 || w >= PATH_MAX) {
                out[0] = '\0';
                return;
            }
            n = (size_t)w;
            p++;
        }
    }
    while (*p != '\0' && n + 1 < PATH_MAX) {
        if (*p == '$') {
            char name[128];
            size_t k = 0;
            const char *q = p + 1;
            bool braces = *q == '{';
            if (braces) {
                q++;
            }
            while ((isalnum((unsigned char)*q) != 0 || *q == '_') && k + 1 < sizeof name) {
                name[k++] = *q++;
            }
            name[k] = '\0';
            bool closed = !braces || *q == '}';
            const char *value = k > 0 && closed ? getenv(name) : NULL;
            if (value != NULL) {
                int w = snprintf(out + n, PATH_MAX - n, "%s", value);
                if (w < 0 || (size_t)w >= PATH_MAX - n) {
                    out[0] = '\0';
                    return;
                }
                n += (size_t)w;
                p = braces ? q + 1 : q;
                continue;
            }
        }
        out[n++] = *p++;
        out[n] = '\0';
    }
}

/* One shape table ("shape" or "shape.lx") over a base. */
static bool read_shape(const struct toml_doc *doc, const char *table, const struct ks_shape *base,
                       struct ks_shape *out, char err[KS_ERR_LEN])
{
    static const char *const keys[3] = {"deadzone", "full_at", "gamma"};
    double *field[3] = {&out->deadzone, &out->full_at, &out->gamma};
    *out = *base;
    for (int i = 0; i < 3; i++) {
        const struct toml_item *it = toml_get(doc, table, keys[i]);
        if (it != NULL) {
            if (it->type != TOML_NUMBER) {
                return BAD(err, "bad shape: %s must be a number%s", keys[i], "");
            }
            *field[i] = it->num;
        }
    }
    const char *why = NULL;
    if (!ks_shape_valid(out, &why)) {
        return BAD(err, "bad shape: %s%s", why, "");
    }
    return true;
}

static bool read_analog(const struct toml_doc *doc, struct ks_preset *p, char err[KS_ERR_LEN])
{
    size_t found = 0;
    for (size_t i = 0; i < doc->count; i++) {
        const struct toml_item *it = &doc->items[i];
        if (strcmp(it->table, "analog") != 0) {
            continue;
        }
        int key = ks_key_index(it->key);
        if (key < 0) {
            return BAD(err, "analog: unknown key '%s'%s", it->key, "");
        }
        int target = it->type == TOML_STRING ? index_of(ks_target_names, KS_TARGETS, it->str) : -1;
        if (target < 0) {
            return BAD(err, "analog: unknown target '%s' for %s", it->type == TOML_STRING ? it->str : "?",
                       it->key);
        }
        if (p->analog_key[target] >= 0) {
            return BAD(err, "analog: %s is used twice%s", ks_target_names[target], "");
        }
        for (int t = 0; t < KS_TARGETS; t++) {
            if (p->analog_key[t] == key) {
                return BAD(err, "analog: key %s is used twice%s", it->key, "");
            }
        }
        p->analog_key[target] = key;
        found++;
    }
    if (found == 0) {
        return BAD(err, "preset has no [analog] keys%s%s", "", "");
    }
    return true;
}

static bool read_buttons(const struct toml_doc *doc, struct ks_preset *p, char err[KS_ERR_LEN])
{
    for (size_t i = 0; i < doc->count; i++) {
        const struct toml_item *it = &doc->items[i];
        if (strcmp(it->table, "buttons") != 0) {
            continue;
        }
        int button = index_of(ks_button_names, KS_BUTTONS, it->key);
        if (button < 0) {
            return BAD(err, "buttons: unknown button '%s'%s", it->key, "");
        }
        int key = it->type == TOML_STRING ? ks_key_index(it->str) : -1;
        if (key < 0) {
            return BAD(err, "buttons: unknown key '%s'%s", it->type == TOML_STRING ? it->str : "?", "");
        }
        for (int t = 0; t < KS_TARGETS; t++) {
            if (p->analog_key[t] == key) {
                return BAD(err, "buttons: %s is already an analog key%s", it->str, "");
            }
        }
        p->button_key[button] = key;
    }
    return true;
}

static bool read_shapes(const struct toml_doc *doc, struct ks_preset *p, char err[KS_ERR_LEN])
{
    struct ks_shape base = KS_SHAPE_DEFAULT;
    struct ks_shape def;
    if (!read_shape(doc, "shape", &base, &def, err)) {
        return false;
    }
    for (int g = 0; g < KS_GROUPS; g++) {
        p->shape[g] = def;
    }
    for (size_t i = 0; i < doc->table_count; i++) {
        const char *t = doc->tables[i];
        if (strncmp(t, "shape.", 6) != 0) {
            continue;
        }
        int g = index_of(group_names, KS_GROUPS, t + 6);
        if (g < 0) {
            return BAD(err, "shape: unknown target '%s'%s", t + 6, "");
        }
        if (!read_shape(doc, t, &def, &p->shape[g], err)) {
            return false;
        }
    }
    return true;
}

static bool read_gate(const struct toml_doc *doc, struct ks_preset *p, char err[KS_ERR_LEN])
{
    const struct toml_item *mode = toml_get(doc, "gate", "mode");
    const struct toml_item *file = toml_get(doc, "gate", "file");
    p->gate = KS_GATE_ALWAYS;
    if (mode != NULL) {
        if (mode->type == TOML_STRING && strcmp(mode->str, "file") == 0) {
            p->gate = KS_GATE_FILE;
        } else if (mode->type != TOML_STRING || strcmp(mode->str, "always") != 0) {
            return BAD(err, "gate.mode must be one of always, file%s%s", "", "");
        }
    }
    if (file != NULL && file->type == TOML_STRING) {
        ks_expand_path(file->str, p->gate_file);
    }
    if (p->gate == KS_GATE_FILE && p->gate_file[0] == '\0') {
        return BAD(err, "gate.mode = \"file\" needs gate.file%s%s", "", "");
    }
    const struct toml_item *slew = toml_get(doc, "steer", "slew");
    if (slew != NULL) {
        if (slew->type != TOML_NUMBER) {
            return BAD(err, "steer.slew must be a number%s%s", "", "");
        }
        if (slew->num < 0) {
            return BAD(err, "steer.slew must be >= 0%s%s", "", "");
        }
        p->slew = slew->num;
    }
    return true;
}

bool ks_preset_parse(const char *ident, const struct toml_doc *doc, struct ks_preset *out,
                     char err[KS_ERR_LEN])
{
    memset(out, 0, sizeof *out);
    err[0] = '\0';
    for (int t = 0; t < KS_TARGETS; t++) {
        out->analog_key[t] = -1;
    }
    for (int b = 0; b < KS_BUTTONS; b++) {
        out->button_key[b] = -1;
    }
    (void)snprintf(out->ident, sizeof out->ident, "%s", ident);
    const struct toml_item *name = toml_get(doc, "", "name");
    (void)snprintf(out->name, sizeof out->name, "%s",
                   name != NULL && name->type == TOML_STRING ? name->str : ident);
    return read_analog(doc, out, err) && read_buttons(doc, out, err) && read_shapes(doc, out, err) &&
           read_gate(doc, out, err);
}

static void ident_of(const char *path, char ident[64])
{
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    (void)snprintf(ident, 64, "%s", base);
    char *dot = strrchr(ident, '.');
    if (dot != NULL) {
        *dot = '\0';
    }
}

bool ks_preset_load(const char *path, struct ks_preset *out, char err[KS_ERR_LEN])
{
    struct toml_doc doc;
    char ident[64];
    ident_of(path, ident);
    bool ok = toml_load(path, &doc);
    if (!ok) {
        (void)snprintf(err, KS_ERR_LEN, "%.150s: %.80s", path, doc.error);
    } else {
        ok = ks_preset_parse(ident, &doc, out, err);
    }
    toml_free(&doc);
    return ok;
}

void ks_preset_slots(const struct ks_preset *p, int slots[KS_MAX_KEYS])
{
    for (int i = 0; i < KS_MAX_KEYS; i++) {
        slots[i] = -1;
    }
    for (int t = 0; t < KS_TARGETS; t++) {
        int key = p->analog_key[t];
        if (key >= 0 && key < KS_MAX_KEYS) {
            slots[key] = (int)ks_target_slot((enum ks_target)t);
        }
    }
}

static int only_toml(const struct dirent *e)
{
    size_t n = strlen(e->d_name);
    return n > 5 && strcmp(e->d_name + n - 5, ".toml") == 0;
}

void ks_preset_load_all(const char *directory, struct ks_preset_set *set)
{
    memset(set, 0, sizeof *set);
    struct dirent **names = NULL;
    int n = scandir(directory, &names, only_toml, alphasort);
    if (n <= 0) {
        free(names);
        return;
    }
    set->good = calloc((size_t)n, sizeof *set->good);
    set->bad = calloc((size_t)n, sizeof *set->bad);
    for (int i = 0; i < n; i++) {
        if (set->good != NULL && set->bad != NULL) {
            char path[PATH_MAX];
            struct ks_bad_preset *b = &set->bad[set->bad_count];
            ident_of(names[i]->d_name, b->ident);
            int w = snprintf(path, sizeof path, "%s/%s", directory, names[i]->d_name);
            if (w < 0 || (size_t)w >= sizeof path) {
                (void)snprintf(b->error, sizeof b->error, "path too long");
                set->bad_count++;
            } else if (ks_preset_load(path, &set->good[set->good_count], b->error)) {
                set->good_count++;
            } else {
                set->bad_count++;
            }
        }
        free(names[i]);
    }
    free(names);
}

void ks_preset_set_free(struct ks_preset_set *set)
{
    free(set->good);
    free(set->bad);
    memset(set, 0, sizeof *set);
}

const struct ks_preset *ks_preset_find(const struct ks_preset_set *set, const char *ident)
{
    for (size_t i = 0; i < set->good_count; i++) {
        if (strcmp(set->good[i].ident, ident) == 0) {
            return &set->good[i];
        }
    }
    return NULL;
}

const char *ks_preset_bad_reason(const struct ks_preset_set *set, const char *ident)
{
    for (size_t i = 0; i < set->bad_count; i++) {
        if (strcmp(set->bad[i].ident, ident) == 0) {
            return set->bad[i].error;
        }
    }
    return NULL;
}

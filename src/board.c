#include "board.h"

#include <jansson.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define FAIL(err, ...) ((void)snprintf((err), KS_BOARD_ERR, __VA_ARGS__), false)

void ks_board_init(struct ks_board *b, ks_link_open_fn open, void *ctx, const char *journal)
{
    memset(b, 0, sizeof *b);
    b->open = open;
    b->ctx = ctx;
    if (journal != NULL) {
        (void)snprintf(b->journal, sizeof b->journal, "%s", journal);
    }
}

size_t ks_board_applied_count(const struct ks_board *b)
{
    size_t n = 0;
    for (size_t i = 0; i < KS_MAX_KEYS; i++) {
        n += b->applied[i].used ? 1U : 0U;
    }
    return n;
}

/* The journal is rewritten after every single change, so it never claims less than the board holds. */
static void save(const struct ks_board *b)
{
    if (b->journal[0] == '\0') {
        return;
    }
    if (ks_board_applied_count(b) == 0) {
        (void)unlink(b->journal);
        return;
    }
    json_t *root = json_object();
    if (root == NULL) {
        return;
    }
    for (size_t i = 0; i < KS_MAX_KEYS && i < ks_keymap_len; i++) {
        const struct ks_applied *a = &b->applied[i];
        if (a->used) {
            json_t *v = json_pack("[iiiii]", (int)a->profile, (int)a->row, (int)a->col, (int)a->prev_adv,
                                  (int)a->prev_data);
            if (v != NULL) {
                (void)json_object_set_new(root, ks_keymap[i].name, v);
            }
        }
    }
    char tmp[PATH_MAX + 8];
    int w = snprintf(tmp, sizeof tmp, "%s.tmp", b->journal);
    if (w > 0 && (size_t)w < sizeof tmp && json_dump_file(root, tmp, JSON_COMPACT) == 0) {
        if (rename(tmp, b->journal) != 0) {
            (void)unlink(tmp);
        }
    }
    json_decref(root);
}

bool ks_board_load_journal(struct ks_board *b)
{
    memset(b->applied, 0, sizeof b->applied);
    if (b->journal[0] == '\0') {
        return false;
    }
    json_t *root = json_load_file(b->journal, 0, NULL);
    if (!json_is_object(root)) {
        json_decref(root);
        return false;
    }
    const char *name;
    json_t *v;
    json_object_foreach(root, name, v)
    {
        int key = ks_key_index(name);
        int f[5];
        if (key < 0 || key >= KS_MAX_KEYS ||
            json_unpack(v, "[iiiii!]", &f[0], &f[1], &f[2], &f[3], &f[4]) != 0) {
            continue;
        }
        bool sane = true;
        for (int i = 0; i < 5; i++) {
            sane = sane && f[i] >= 0 && f[i] <= 255;
        }
        if (sane) {
            struct ks_applied a = {true, (unsigned)f[0], (unsigned)f[1], (unsigned)f[2], (unsigned)f[3],
                                   (unsigned)f[4]};
            b->applied[key] = a;
        }
    }
    json_decref(root);
    return ks_board_applied_count(b) > 0;
}

static struct ks_link *open_link(struct ks_board *b, char err[KS_BOARD_ERR])
{
    struct ks_link *link = b->open != NULL ? b->open(b->ctx) : NULL;
    if (link == NULL) {
        (void)FAIL(err, "keyboard not found on the cable (the dongle cannot be configured)");
    }
    return link;
}

bool ks_board_info(struct ks_board *b, struct ks_board_info *out, char err[KS_BOARD_ERR])
{
    struct ks_link *link = open_link(b, err);
    if (link == NULL) {
        return false;
    }
    uint8_t req[KS_REPORT_LEN];
    uint8_t r[KS_REPORT_LEN];
    bool ok;
    ks_fw_get_profiles_info(req);
    ok = link->request(link, req, r, err);
    if (ok) {
        out->profiles = ks_fw_parse_profiles_info(r);
        ks_fw_get_mode(req);
        ok = link->request(link, req, r, err);
    }
    if (ok) {
        out->mode = ks_fw_parse_mode(r);
        ks_fw_get_curve(req);
        ok = link->request(link, req, r, err);
    }
    if (ok) {
        out->curve = ks_fw_parse_curve(r);
    }
    link->close(link);
    return ok;
}

static bool restore_one(struct ks_board *b, struct ks_link *link, size_t key, char err[KS_BOARD_ERR])
{
    const struct ks_applied *a = &b->applied[key];
    uint8_t req[KS_REPORT_LEN];
    uint8_t r[KS_REPORT_LEN];
    /* it was an analog key before us: back to that; anything else: a plain key */
    if (a->prev_adv != KS_AKM_GAMEPAD || !ks_fw_set_gamepad(req, a->profile, a->row, a->col, a->prev_data)) {
        ks_fw_clear(req, a->profile, a->row, a->col);
    }
    if (!link->request(link, req, r, err)) {
        return false;
    }
    if (!ks_fw_ok(r)) {
        return FAIL(err, "board refused to restore %s", ks_keymap[key].name);
    }
    b->applied[key].used = false;
    save(b);
    return true;
}

static bool apply_one(struct ks_board *b, struct ks_link *link, size_t key, unsigned profile, unsigned slot,
                      char err[KS_BOARD_ERR])
{
    uint8_t req[KS_REPORT_LEN];
    uint8_t r[KS_REPORT_LEN];
    unsigned row = ks_keymap[key].row;
    unsigned col = ks_keymap[key].col;
    struct ks_key_config prev;
    if (b->applied[key].used && b->applied[key].profile == profile) {
        prev.adv_mode = b->applied[key].prev_adv;
        prev.data = b->applied[key].prev_data;
    } else {
        ks_fw_get_key_config(req, profile, row, col);
        if (!link->request(link, req, r, err)) {
            return false;
        }
        prev = ks_fw_parse_key_config(r);
    }
    if (!ks_fw_set_gamepad(req, profile, row, col, slot)) {
        return FAIL(err, "bad axis slot %u for %s", slot, ks_keymap[key].name);
    }
    if (!link->request(link, req, r, err)) {
        return false;
    }
    if (!ks_fw_ok(r)) {
        return FAIL(err, "board refused analog mode for %s", ks_keymap[key].name);
    }
    struct ks_applied a = {true, profile, row, col, prev.adv_mode, prev.data};
    b->applied[key] = a;
    save(b);
    return true;
}

bool ks_board_apply(struct ks_board *b, const int slots[KS_MAX_KEYS], char err[KS_BOARD_ERR])
{
    struct ks_link *link = open_link(b, err);
    if (link == NULL) {
        return false;
    }
    uint8_t req[KS_REPORT_LEN];
    uint8_t r[KS_REPORT_LEN];
    unsigned profile = 0;
    ks_fw_get_mode(req);
    bool ok = link->request(link, req, r, err);
    if (ok && ks_fw_parse_mode(r).xinput) {
        ok = FAIL(err, "board is in its own XInput mode: analog keys do not reach the HID joystick");
    }
    if (ok) {
        ks_fw_get_profiles_info(req);
        ok = link->request(link, req, r, err);
    }
    if (ok) {
        profile = ks_fw_parse_profiles_info(r).current;
    }
    for (size_t key = 0; ok && key < KS_MAX_KEYS && key < ks_keymap_len; key++) {
        if (b->applied[key].used && slots[key] < 0) {
            ok = restore_one(b, link, key, err);
        }
    }
    for (size_t key = 0; ok && key < KS_MAX_KEYS && key < ks_keymap_len; key++) {
        if (slots[key] >= 0) {
            ok = apply_one(b, link, key, profile, (unsigned)slots[key], err);
        }
    }
    link->close(link);
    return ok;
}

bool ks_board_restore(struct ks_board *b, char err[KS_BOARD_ERR])
{
    if (ks_board_applied_count(b) == 0) {
        return true;
    }
    char unused[KS_BOARD_ERR];
    struct ks_link *link = open_link(b, unused);
    if (link == NULL) {
        /* unplugged: the board forgot our changes by itself (RAM only) */
        ks_board_forget(b);
        return true;
    }
    bool ok = true;
    for (size_t key = 0; ok && key < KS_MAX_KEYS && key < ks_keymap_len; key++) {
        if (b->applied[key].used) {
            ok = restore_one(b, link, key, err);
        }
    }
    link->close(link);
    return ok;
}

void ks_board_forget(struct ks_board *b)
{
    memset(b->applied, 0, sizeof b->applied);
    save(b);
}

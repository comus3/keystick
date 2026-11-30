#include "daemon.h"

#include <errno.h>
#include <jansson.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

__attribute__((format(printf, 2, 3))) static void logf_(struct ks_daemon *d, const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (d->world.log != NULL) {
        d->world.log(d->world.ctx, line);
    }
}

void ks_daemon_init(struct ks_daemon *d, const struct ks_world *world, const struct ks_config *cfg)
{
    char journal[PATH_MAX];
    memset(d, 0, sizeof *d);
    d->world = *world;
    d->cfg = cfg;
    d->devs.joy_fd = d->devs.kbd_fd = -1;
    d->gate_open = KS_YES;
    d->gate_manual = KS_UNKNOWN;
    (void)mkdir(cfg->state_dir, 0700);
    int w = snprintf(journal, sizeof journal, "%s/applied.json", cfg->state_dir);
    ks_board_init(&d->board, world->link_open, world->ctx, w > 0 && (size_t)w < sizeof journal ? journal : NULL);
}

void ks_daemon_recover(struct ks_daemon *d)
{
    if (ks_board_load_journal(&d->board)) {
        char err[KS_BOARD_ERR] = "";
        logf_(d, "restoring keys left in analog mode by a previous run");
        if (!ks_board_restore(&d->board, err)) {
            logf_(d, "could not restore keys: %s (replug the keyboard to reset them)", err);
        }
    }
}

/* -- gate + board ------------------------------------------------------------------------- */

static void set_analog(struct ks_daemon *d, bool live)
{
    char err[KS_BOARD_ERR] = "";
    bool ok;
    if (live) {
        int slots[KS_MAX_KEYS];
        ks_preset_slots(&d->preset, slots);
        ok = ks_board_apply(&d->board, slots, err);
    } else {
        ok = ks_board_restore(&d->board, err);
    }
    if (ok) {
        d->analog_live = live;
        d->error[0] = '\0';
    } else {
        (void)snprintf(d->error, sizeof d->error, "%s", err);
        d->analog_live = ks_board_applied_count(&d->board) > 0;
        logf_(d, "board: %s", err);
    }
}

static bool gate_wanted(struct ks_daemon *d)
{
    if (d->gate_manual != KS_UNKNOWN) {
        return d->gate_manual == KS_YES;
    }
    if (d->preset.gate != KS_GATE_FILE) {
        return true;
    }
    /* the game rewrites the file every second: an old "1" means the game died or froze, and the
     * keys must go back to typing */
    struct stat st;
    if (stat(d->preset.gate_file, &st) != 0 ||
        d->world.wall(d->world.ctx) - (double)st.st_mtime > KS_GATE_STALE) {
        return false;
    }
    FILE *f = fopen(d->preset.gate_file, "r");
    if (f == NULL) {
        return false;
    }
    char text[9] = "";
    size_t n = fread(text, 1, sizeof text - 1, f);
    (void)fclose(f);
    text[n] = '\0';
    char *p = text;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
        p++;
    }
    return p[0] == '1' && (p[1] == '\0' || p[1] == '\n' || p[1] == '\r' || p[1] == ' ' || p[1] == '\t');
}

static void sync_gate(struct ks_daemon *d)
{
    enum ks_tristate want = gate_wanted(d) ? KS_YES : KS_NO;
    if (want != d->gate_open) {
        d->gate_open = want;
        set_analog(d, want == KS_YES);
        /* both ways: closing must not leave the game a held pad, opening must start from rest */
        struct ks_state st = ks_mixer_neutral(&d->mixer);
        if (d->pad != NULL) {
            d->pad->send(d->pad, &st);
        }
    }
}

/* -- lifecycle ---------------------------------------------------------------------------- */

static void off_locked(struct ks_daemon *d)
{
    if (!d->on) {
        return;
    }
    set_analog(d, false);
    if (d->pad != NULL) {
        d->pad->close(d->pad);
        d->pad = NULL;
    }
    d->world.close_devs(d->world.ctx, &d->devs);
    d->devs.joy_fd = d->devs.kbd_fd = -1;
    d->on = false;
    d->waiting = false;
    d->has_game = false;
    d->by_game[0] = '\0';
}

static void set_game(struct ks_daemon *d, const char *by_game)
{
    d->has_game = by_game != NULL;
    (void)snprintf(d->by_game, sizeof d->by_game, "%s", by_game != NULL ? by_game : "");
}

/* A stale "1" from a crashed game must not open the gate. */
static void reset_gate_file(struct ks_daemon *d)
{
    char dir[PATH_MAX];
    (void)snprintf(dir, sizeof dir, "%s", d->preset.gate_file);
    char *slash = strrchr(dir, '/');
    if (slash != NULL && slash != dir) {
        *slash = '\0';
        for (char *p = dir + 1; *p != '\0'; p++) {
            if (*p == '/') {
                *p = '\0';
                (void)mkdir(dir, 0700);
                *p = '/';
            }
        }
        (void)mkdir(dir, 0700);
    }
    FILE *f = fopen(d->preset.gate_file, "w");
    if (f == NULL) {
        logf_(d, "gate file %s: %s", d->preset.gate_file, strerror(errno));
        return;
    }
    (void)fputs("0", f);
    (void)fclose(f);
}

void ks_daemon_on(struct ks_daemon *d, const char *ident, const char *by_game, char reply[KS_REPLY_LEN])
{
    struct ks_preset_set set;
    ks_preset_load_all(d->cfg->presets_dir, &set);
    const struct ks_preset *p = ks_preset_find(&set, ident);
    if (p == NULL) {
        const char *why = ks_preset_bad_reason(&set, ident);
        if (why != NULL) {
            (void)snprintf(reply, KS_REPLY_LEN, "error: %s", why);
        } else {
            (void)snprintf(reply, KS_REPLY_LEN, "error: no preset named %.80s", ident);
        }
        ks_preset_set_free(&set);
        return;
    }
    if (d->on && strcmp(d->preset.ident, ident) == 0 && d->error[0] == '\0') {
        /* already on: keep it (and keep the game that owns it) instead of reopening devices */
        if (by_game != NULL) {
            set_game(d, by_game);
        }
        ks_preset_set_free(&set);
        (void)snprintf(reply, KS_REPLY_LEN, "ok");
        return;
    }
    off_locked(d);
    struct ks_preset chosen = *p;
    ks_preset_set_free(&set);
    if (!d->world.find(d->world.ctx, &d->devs)) {
        d->devs.joy_fd = d->devs.kbd_fd = -1;
        (void)snprintf(reply, KS_REPLY_LEN, "error: keyboard joystick interface not found");
        return;
    }
    d->on = true;
    d->preset = chosen;
    ks_mixer_init(&d->mixer, &d->preset);
    set_game(d, by_game);
    d->gate_manual = KS_UNKNOWN;
    d->error[0] = '\0';
    char err[160] = "";
    d->pad = d->world.pad_open(d->world.ctx, err, sizeof err);
    if (d->pad == NULL) {
        off_locked(d);
        (void)snprintf(reply, KS_REPLY_LEN, "error: cannot create the virtual controller: %s", err);
        return;
    }
    if (d->preset.gate == KS_GATE_FILE) {
        reset_gate_file(d);
    }
    d->gate_open = KS_UNKNOWN;
    sync_gate(d);
    if (d->error[0] != '\0') {
        (void)snprintf(reply, KS_REPLY_LEN, "error: %s", d->error);
    } else {
        (void)snprintf(reply, KS_REPLY_LEN, "ok");
    }
}

void ks_daemon_off(struct ks_daemon *d)
{
    off_locked(d);
}

void ks_daemon_set_gate(struct ks_daemon *d, enum ks_tristate value, char reply[KS_REPLY_LEN])
{
    if (!d->on) {
        (void)snprintf(reply, KS_REPLY_LEN, "error: off");
        return;
    }
    d->gate_manual = value;
    sync_gate(d);
    if (d->error[0] != '\0') {
        (void)snprintf(reply, KS_REPLY_LEN, "error: %s", d->error);
    } else {
        (void)snprintf(reply, KS_REPLY_LEN, "ok");
    }
}

void ks_daemon_shutdown(struct ks_daemon *d)
{
    off_locked(d);
}

/* -- inputs ------------------------------------------------------------------------------- */

void ks_daemon_input(struct ks_daemon *d, const struct ks_input *in)
{
    if (!d->on || d->waiting) {
        return;
    }
    if (in->kind == KS_IN_AXIS) {
        ks_mixer_set_axis(&d->mixer, (enum ks_axis)in->index, in->value);
    } else {
        ks_mixer_set_key(&d->mixer, in->index, in->value != 0);
    }
}

/* The board went away (unplug, sleep): it forgot our key modes. Wait for it and redo. */
void ks_daemon_lost(struct ks_daemon *d)
{
    if (!d->on || d->waiting) {
        return;
    }
    logf_(d, "keyboard gone; waiting for it");
    d->world.close_devs(d->world.ctx, &d->devs);
    d->devs.joy_fd = d->devs.kbd_fd = -1;
    ks_board_forget(&d->board);
    d->analog_live = false;
    struct ks_state st = ks_mixer_neutral(&d->mixer);
    d->pad->send(d->pad, &st);
    d->waiting = true;
    d->next_probe = d->world.mono(d->world.ctx) + KS_REPLUG_PROBE;
}

static void probe(struct ks_daemon *d)
{
    double now = d->world.mono(d->world.ctx);
    if (now < d->next_probe) {
        return;
    }
    d->next_probe = now + KS_REPLUG_PROBE;
    if (!d->world.find(d->world.ctx, &d->devs)) {
        d->devs.joy_fd = d->devs.kbd_fd = -1;
        return;
    }
    d->waiting = false;
    ks_mixer_init(&d->mixer, &d->preset);
    d->gate_open = KS_UNKNOWN; /* the manual override, if any, is kept */
    d->world.sleep(d->world.ctx, KS_REPLUG_SETTLE);
    sync_gate(d);
    logf_(d, "keyboard back; preset %s re-applied", d->preset.ident);
}

void ks_daemon_tick(struct ks_daemon *d)
{
    if (!d->on) {
        return;
    }
    if (d->waiting) {
        probe(d);
        return;
    }
    if (!d->world.joy_present(d->world.ctx, &d->devs)) {
        ks_daemon_lost(d);
        return;
    }
    sync_gate(d);
    if (d->gate_open == KS_YES) {
        struct ks_state st = ks_mixer_state(&d->mixer, d->world.mono(d->world.ctx));
        d->pad->send(d->pad, &st);
    }
}

/* -- status + control --------------------------------------------------------------------- */

char *ks_daemon_status(struct ks_daemon *d)
{
    struct ks_preset_set set;
    ks_preset_load_all(d->cfg->presets_dir, &set);
    json_t *keys = json_array();
    json_t *presets = json_array();
    json_t *broken = json_object();
    for (size_t i = 0; i < KS_MAX_KEYS && i < ks_keymap_len; i++) {
        if (d->board.applied[i].used) {
            (void)json_array_append_new(keys, json_string(ks_keymap[i].name));
        }
    }
    for (size_t i = 0; i < set.good_count; i++) {
        (void)json_array_append_new(presets, json_string(set.good[i].ident));
    }
    for (size_t i = 0; i < set.bad_count; i++) {
        (void)json_object_set_new(broken, set.bad[i].ident, json_string(set.bad[i].error));
    }
    ks_preset_set_free(&set);
    json_t *gate = !d->on || d->gate_open == KS_UNKNOWN ? json_null() : json_boolean(d->gate_open == KS_YES);
    json_t *root = json_pack("{s:s, s:o, s:o, s:o, s:o, s:s, s:o, s:o}", "state", d->on ? "on" : "off",
                             "preset", d->on ? json_string(d->preset.ident) : json_null(), "gate", gate,
                             "analog_keys", keys, "by_game", d->has_game ? json_string(d->by_game) : json_null(),
                             "error", d->error, "presets", presets, "broken_presets", broken);
    if (root == NULL) {
        return NULL;
    }
    char *text = json_dumps(root, JSON_COMPACT | JSON_SORT_KEYS);
    json_decref(root);
    return text;
}

char *ks_daemon_handle(struct ks_daemon *d, const char *line)
{
    char copy[256];
    char *words[4] = {NULL, NULL, NULL, NULL};
    int count = 0;
    char *save = NULL;
    (void)snprintf(copy, sizeof copy, "%s", line);
    for (char *w = strtok_r(copy, " \t\r\n", &save); w != NULL && count < 4; w = strtok_r(NULL, " \t\r\n", &save)) {
        words[count++] = w;
    }
    char reply[KS_REPLY_LEN] = "error: unknown command";
    if (count == 1 && strcmp(words[0], "status") == 0) {
        return ks_daemon_status(d);
    }
    if (count == 2 && strcmp(words[0], "on") == 0) {
        ks_daemon_on(d, words[1], NULL, reply);
    } else if (count == 1 && strcmp(words[0], "off") == 0) {
        ks_daemon_off(d);
        (void)snprintf(reply, sizeof reply, "ok");
    } else if (count == 2 && strcmp(words[0], "gate") == 0) {
        if (strcmp(words[1], "on") == 0) {
            ks_daemon_set_gate(d, KS_YES, reply);
        } else if (strcmp(words[1], "off") == 0) {
            ks_daemon_set_gate(d, KS_NO, reply);
        } else if (strcmp(words[1], "auto") == 0) {
            ks_daemon_set_gate(d, KS_UNKNOWN, reply);
        }
    }
    return strdup(reply);
}

void ks_daemon_game_event(struct ks_daemon *d, const char *topic, const char *key)
{
    if (strcmp(topic, "game.start") == 0) {
        const char *preset = ks_config_preset_for(d->cfg, key);
        if (preset != NULL) {
            char reply[KS_REPLY_LEN];
            logf_(d, "game %s started: preset %s", key, preset);
            ks_daemon_on(d, preset, key, reply);
            if (strcmp(reply, "ok") != 0) {
                logf_(d, "preset %s: %s", preset, reply);
            }
        }
    } else if (strcmp(topic, "game.quit") == 0) {
        if (d->on && d->has_game && strcmp(d->by_game, key) == 0) {
            logf_(d, "game %s quit: off", key);
            ks_daemon_off(d);
        }
    }
}

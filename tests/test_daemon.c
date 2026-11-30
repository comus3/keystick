/* The daemon's logic against a pretend board, pretend devices, a pretend controller and clock. */
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include "check.h"
#include "daemon.h"
#include "fake.h"

#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)
#define GAME "launcher:game one"

static const char PRESET[] = "[analog]\na = \"lx-\"\nd = \"lx+\"\nw = \"rt\"\ns = \"lt\"\n"
                             "[shape]\ndeadzone = 0.0\nfull_at = 1.0\n";

struct fake_pad {
    struct ks_pad base;
    struct rig *rig;
};

struct rig {
    struct fake_board board;
    struct ks_config cfg;
    struct ks_game games[1];
    struct ks_daemon d;
    char dir[64];
    char gate[128];
    bool joy_found;    /* the finder sees the board */
    bool joy_present;  /* its node still exists */
    bool pad_fails;
    int finds;
    int pads_opened;
    int pads_closed;
    int sends;
    struct ks_state last;
    double mono;
    double slept;
};

static void pad_send(struct ks_pad *pad, const struct ks_state *st)
{
    struct rig *r = ((struct fake_pad *)pad)->rig;
    r->sends++;
    r->last = *st;
}

static void pad_close(struct ks_pad *pad)
{
    ((struct fake_pad *)pad)->rig->pads_closed++;
    free(pad);
}

static struct ks_pad *w_pad_open(void *ctx, char *err, size_t errlen)
{
    struct rig *r = ctx;
    if (r->pad_fails) {
        (void)snprintf(err, errlen, "no uinput here");
        return NULL;
    }
    struct fake_pad *p = calloc(1, sizeof *p);
    if (p == NULL) {
        return NULL;
    }
    p->base.send = pad_send;
    p->base.close = pad_close;
    p->rig = r;
    r->pads_opened++;
    return &p->base;
}

static struct ks_link *w_link_open(void *ctx)
{
    return fake_open(&((struct rig *)ctx)->board);
}

static bool w_find(void *ctx, struct ks_devs *out)
{
    struct rig *r = ctx;
    r->finds++;
    memset(out, 0, sizeof *out);
    out->joy_fd = out->kbd_fd = -1;
    if (r->joy_found) {
        r->joy_present = true;
    }
    return r->joy_found;
}

static void w_close_devs(void *ctx, struct ks_devs *devs)
{
    (void)ctx;
    (void)devs;
}

static bool w_joy_present(void *ctx, const struct ks_devs *devs)
{
    (void)devs;
    return ((struct rig *)ctx)->joy_present;
}

static double w_mono(void *ctx)
{
    return ((struct rig *)ctx)->mono;
}

static double w_wall(void *ctx)
{
    (void)ctx;
    return (double)time(NULL);
}

static void w_sleep(void *ctx, double seconds)
{
    ((struct rig *)ctx)->slept += seconds;
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (f != NULL) {
        (void)fputs(text, f);
        (void)fclose(f);
    }
}

static struct ks_world world_of(struct rig *r)
{
    struct ks_world w = {
        .ctx = r,
        .link_open = w_link_open,
        .find = w_find,
        .close_devs = w_close_devs,
        .joy_present = w_joy_present,
        .pad_open = w_pad_open,
        .mono = w_mono,
        .wall = w_wall,
        .sleep = w_sleep,
        .log = NULL,
    };
    return w;
}

/* A fresh daemon over a fresh directory: presets drive, gated (file gate), broken. */
static struct rig *rig_new(void)
{
    struct rig *r = calloc(1, sizeof *r);
    char path[PATH_MAX + 32];
    char text[512];
    if (r == NULL) {
        abort();
    }
    (void)snprintf(r->dir, sizeof r->dir, "/tmp/keystick-test-XXXXXX");
    if (mkdtemp(r->dir) == NULL) {
        abort();
    }
    (void)snprintf(r->cfg.presets_dir, sizeof r->cfg.presets_dir, "%s/presets", r->dir);
    (void)snprintf(r->cfg.state_dir, sizeof r->cfg.state_dir, "%s/state", r->dir);
    (void)mkdir(r->cfg.presets_dir, 0700);
    (void)snprintf(r->gate, sizeof r->gate, "%s/gate", r->dir);
    (void)snprintf(path, sizeof path, "%s/drive.toml", r->cfg.presets_dir);
    write_file(path, PRESET);
    (void)snprintf(path, sizeof path, "%s/gated.toml", r->cfg.presets_dir);
    (void)snprintf(text, sizeof text, "%s[gate]\nmode = \"file\"\nfile = \"%s\"\n", PRESET, r->gate);
    write_file(path, text);
    (void)snprintf(path, sizeof path, "%s/broken.toml", r->cfg.presets_dir);
    write_file(path, "[analog]\nzz = 1\n");
    (void)snprintf(r->games[0].key, sizeof r->games[0].key, "%s", GAME);
    (void)snprintf(r->games[0].preset, sizeof r->games[0].preset, "gated");
    r->cfg.games = r->games;
    r->cfg.game_count = 1;
    r->joy_found = r->joy_present = true;
    struct ks_world w = world_of(r);
    ks_daemon_init(&r->d, &w, &r->cfg);
    return r;
}

static void rig_free(struct rig *r)
{
    static const char *const files[] = {"presets/drive.toml", "presets/gated.toml", "presets/broken.toml",
                                        "state/applied.json", "gate", "presets", "state", ""};
    ks_daemon_shutdown(&r->d);
    CHECK(r->board.open_links == 0);
    CHECK(r->pads_opened == r->pads_closed);
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        char path[PATH_MAX + 32];
        (void)snprintf(path, sizeof path, "%s/%s", r->dir, files[i]);
        if (unlink(path) != 0) {
            (void)rmdir(path);
        }
    }
    free(r);
}

static bool on(struct rig *r, const char *ident, char reply[KS_REPLY_LEN])
{
    ks_daemon_on(&r->d, ident, NULL, reply);
    return strcmp(reply, "ok") == 0;
}

static void axis(struct rig *r, enum ks_axis a, int value)
{
    struct ks_input in = {KS_IN_AXIS, a, value};
    ks_daemon_input(&r->d, &in);
}

/* One field of the status as text ("null" for JSON null, "true"/"false" for booleans). */
static void status_field(struct rig *r, const char *field, char out[128])
{
    char *text = ks_daemon_status(&r->d);
    json_t *root = json_loads(text != NULL ? text : "", 0, NULL);
    const json_t *v = json_object_get(root, field);
    CHECK(json_is_object(root) && v != NULL);
    if (json_is_string(v)) {
        (void)snprintf(out, 128, "%s", json_string_value(v));
    } else {
        (void)snprintf(out, 128, "%s", json_is_null(v) ? "null" : json_is_true(v) ? "true" : "false");
    }
    json_decref(root);
    free(text);
}

static bool status_is(struct rig *r, const char *field, const char *want)
{
    char got[128];
    status_field(r, field, got);
    return strcmp(got, want) == 0;
}

/* ------------------------------------------------------------------------------------------- */

static void test_on_puts_keys_in_analog_mode_and_off_restores(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    CHECK(fake_slot(&r->board, 0, "w") == KS_SLOT_Z_POS && fake_analog_count(&r->board, 0) == 4);
    CHECK(r->d.analog_live);
    ks_daemon_off(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0 && r->pads_closed == 1 && !r->d.on);
    rig_free(r);
}

static void test_axes_reach_the_pad(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    axis(r, KS_AX_X, 127);
    axis(r, KS_AX_Z, 127);
    ks_daemon_tick(&r->d);
    CHECK(NEAR(r->last.lx, 1.0) && NEAR(r->last.rt, 1.0) && r->last.lt == 0.0);
    rig_free(r);
}

static void test_unknown_and_broken_presets(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(!on(r, "nope", reply) && strncmp(reply, "error", 5) == 0);
    CHECK(!on(r, "broken", reply) && strncmp(reply, "error", 5) == 0 && strstr(reply, "zz") != NULL);
    CHECK(status_is(r, "state", "off"));
    rig_free(r);
}

static void test_file_gate_follows_the_file(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "gated", reply));
    CHECK(fake_analog_count(&r->board, 0) == 0); /* gate closed: keys still type */
    write_file(r->gate, "1");
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 4);
    axis(r, KS_AX_Z, 127);
    ks_daemon_tick(&r->d);
    CHECK(NEAR(r->last.rt, 1.0));
    write_file(r->gate, "0");
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0 && r->last.rt == 0.0);
    write_file(r->gate, "1\n"); /* a newline after the digit is still "1" */
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 4);
    write_file(r->gate, "10");
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0);
    rig_free(r);
}

static void test_reopening_the_gate_forgets_held_axes(void)
{
    /* Leaving the car with W and D held: the keys go back to typing, so the board never reports
     * their release on the joystick. The next time in a car must start from rest. */
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "gated", reply));
    write_file(r->gate, "1");
    ks_daemon_tick(&r->d);
    axis(r, KS_AX_Z, 127);
    axis(r, KS_AX_X, 127);
    ks_daemon_tick(&r->d);
    CHECK(NEAR(r->last.rt, 1.0) && NEAR(r->last.lx, 1.0));
    write_file(r->gate, "0");
    ks_daemon_tick(&r->d);
    write_file(r->gate, "1");
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 4);
    CHECK(r->last.rt == 0.0 && r->last.lx == 0.0);
    rig_free(r);
}

static void test_switching_on_resets_a_stale_gate_file(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    write_file(r->gate, "1"); /* left by a game that crashed */
    CHECK(on(r, "gated", reply));
    CHECK(fake_analog_count(&r->board, 0) == 0);
    rig_free(r);
}

static void test_manual_gate_overrides(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "gated", reply));
    ks_daemon_set_gate(&r->d, KS_YES, reply);
    CHECK(strcmp(reply, "ok") == 0 && fake_analog_count(&r->board, 0) == 4);
    ks_daemon_set_gate(&r->d, KS_NO, reply);
    CHECK(strcmp(reply, "ok") == 0 && fake_analog_count(&r->board, 0) == 0);
    ks_daemon_off(&r->d);
    ks_daemon_set_gate(&r->d, KS_YES, reply);
    CHECK(strcmp(reply, "error: off") == 0);
    rig_free(r);
}

static void test_game_events_switch_the_preset(void)
{
    struct rig *r = rig_new();
    ks_daemon_game_event(&r->d, "game.start", "steam:1");
    CHECK(status_is(r, "state", "off"));
    ks_daemon_game_event(&r->d, "game.start", GAME);
    CHECK(status_is(r, "preset", "gated") && status_is(r, "by_game", GAME));
    ks_daemon_game_event(&r->d, "game.quit", "steam:1"); /* another game quitting changes nothing */
    CHECK(status_is(r, "state", "on"));
    ks_daemon_game_event(&r->d, "game.quit", GAME);
    CHECK(status_is(r, "state", "off") && status_is(r, "by_game", "null"));
    ks_daemon_game_event(&r->d, "game.other", GAME);
    CHECK(status_is(r, "state", "off"));
    rig_free(r);
}

static void test_a_manual_preset_survives_a_game_quit(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    ks_daemon_game_event(&r->d, "game.quit", GAME);
    CHECK(status_is(r, "state", "on"));
    rig_free(r);
}

static void test_recover_restores_keys_left_by_a_dead_daemon(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    CHECK(fake_analog_count(&r->board, 0) == 4);
    /* a new daemon on the same state directory; the old one never cleaned up */
    static struct ks_daemon d2;
    struct ks_world w = world_of(r);
    ks_daemon_init(&d2, &w, &r->cfg);
    ks_daemon_recover(&d2);
    CHECK(fake_analog_count(&r->board, 0) == 0);
    /* the old one, told to stop afterwards, must not undo anything twice or fail */
    ks_daemon_off(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0);
    rig_free(r);
}

static void test_board_refusing_is_reported_not_fatal(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    char err[128];
    r->board.refuse = true;
    CHECK(!on(r, "drive", reply) && strncmp(reply, "error", 5) == 0);
    status_field(r, "error", err);
    CHECK(err[0] != '\0');
    r->board.refuse = false;
    ks_daemon_off(&r->d);
    CHECK(status_is(r, "state", "off") && status_is(r, "error", ""));
    rig_free(r);
}

static void test_handle_parses_commands(void)
{
    struct rig *r = rig_new();
    char *a = ks_daemon_handle(&r->d, "bogus");
    char *b = ks_daemon_handle(&r->d, "on drive");
    char *c = ks_daemon_handle(&r->d, "gate off");
    char *e = ks_daemon_handle(&r->d, "gate auto");
    char *f = ks_daemon_handle(&r->d, "status");
    char *g = ks_daemon_handle(&r->d, "gate sideways");
    char *h = ks_daemon_handle(&r->d, "on");
    char *i = ks_daemon_handle(&r->d, "  off  \r");
    char *j = ks_daemon_handle(&r->d, "");
    CHECK(a != NULL && strncmp(a, "error", 5) == 0);
    CHECK(b != NULL && strcmp(b, "ok") == 0);
    CHECK(c != NULL && strcmp(c, "ok") == 0 && e != NULL && strcmp(e, "ok") == 0);
    CHECK(f != NULL && strstr(f, "\"preset\":\"drive\"") != NULL);
    CHECK(g != NULL && strncmp(g, "error", 5) == 0 && h != NULL && strncmp(h, "error", 5) == 0);
    CHECK(i != NULL && strcmp(i, "ok") == 0 && !r->d.on);
    CHECK(j != NULL && strncmp(j, "error", 5) == 0);
    free(a);
    free(b);
    free(c);
    free(e);
    free(f);
    free(g);
    free(h);
    free(i);
    free(j);
    rig_free(r);
}

static void test_status_lists_presets_and_keys(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    char *text = ks_daemon_status(&r->d);
    json_t *root = json_loads(text != NULL ? text : "", 0, NULL);
    CHECK(json_is_object(root));
    const json_t *keys = json_object_get(root, "analog_keys");
    const json_t *presets = json_object_get(root, "presets");
    CHECK(json_array_size(keys) == 4 && json_array_size(presets) == 2);
    CHECK(strcmp(json_string_value(json_array_get(presets, 0)), "drive") == 0);
    CHECK(strcmp(json_string_value(json_array_get(presets, 1)), "gated") == 0);
    CHECK(json_is_string(json_object_get(json_object_get(root, "broken_presets"), "broken")));
    CHECK(json_is_true(json_object_get(root, "gate")));
    json_decref(root);
    free(text);
    rig_free(r);
}

static void test_switching_the_same_preset_on_again_keeps_its_game(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    ks_daemon_game_event(&r->d, "game.start", GAME);
    CHECK(on(r, "gated", reply));   /* by hand, while the game owns it */
    CHECK(r->pads_opened == 1);     /* no second controller, devices not reopened */
    CHECK(r->finds == 1);
    ks_daemon_game_event(&r->d, "game.quit", GAME);
    CHECK(status_is(r, "state", "off"));
    rig_free(r);
}

static void test_a_stale_gate_file_closes_the_gate(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "gated", reply));
    write_file(r->gate, "1");
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 4);
    struct utimbuf old = {time(NULL) - 60, time(NULL) - 60}; /* the game stopped refreshing it */
    CHECK(utime(r->gate, &old) == 0);
    ks_daemon_tick(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0);
    rig_free(r);
}

static void test_no_joystick_and_no_uinput(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    r->joy_found = false;
    CHECK(!on(r, "drive", reply) && strstr(reply, "joystick interface not found") != NULL);
    CHECK(!r->d.on && fake_analog_count(&r->board, 0) == 0);
    r->joy_found = true;
    r->pad_fails = true;
    CHECK(!on(r, "drive", reply) && strstr(reply, "virtual controller") != NULL);
    CHECK(!r->d.on && fake_analog_count(&r->board, 0) == 0);
    r->pad_fails = false;
    CHECK(on(r, "drive", reply));
    rig_free(r);
}

/* Unplug: the controller goes neutral and stays; when the board is back the keys are switched
 * again (the board forgot them), after a short settle time. */
static void test_replug(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    axis(r, KS_AX_Z, 127);
    ks_daemon_tick(&r->d);
    CHECK(NEAR(r->last.rt, 1.0));
    /* the board loses power: its RAM-only key modes are gone, its nodes disappear */
    memset(r->board.adv, 0, sizeof r->board.adv);
    r->joy_present = false;
    r->joy_found = false;
    r->board.absent = true;
    ks_daemon_tick(&r->d);
    CHECK(r->d.waiting && r->last.rt == 0.0 && ks_board_applied_count(&r->d.board) == 0);
    CHECK(status_is(r, "state", "on"));
    int finds = r->finds;
    ks_daemon_tick(&r->d); /* too early to look again */
    CHECK(r->finds == finds);
    axis(r, KS_AX_Z, 127); /* nothing is read while waiting */
    r->mono += 1.1;
    ks_daemon_tick(&r->d);
    CHECK(r->finds == finds + 1 && r->d.waiting);
    r->joy_found = true;
    r->board.absent = false;
    r->mono += 1.1;
    ks_daemon_tick(&r->d);
    CHECK(!r->d.waiting && fake_analog_count(&r->board, 0) == 4 && r->slept >= KS_REPLUG_SETTLE);
    ks_daemon_tick(&r->d);
    CHECK(r->last.rt == 0.0); /* the mixer started fresh */
    /* a read error on a node is the same thing */
    ks_daemon_lost(&r->d);
    CHECK(r->d.waiting);
    ks_daemon_off(&r->d); /* switching off while waiting works */
    CHECK(!r->d.on && !r->d.waiting);
    rig_free(r);
}

static void test_replug_keeps_a_manual_gate(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "gated", reply));
    ks_daemon_set_gate(&r->d, KS_YES, reply);
    CHECK(fake_analog_count(&r->board, 0) == 4);
    memset(r->board.adv, 0, sizeof r->board.adv);
    ks_daemon_lost(&r->d);
    r->mono += 1.1;
    ks_daemon_tick(&r->d);
    CHECK(!r->d.waiting && fake_analog_count(&r->board, 0) == 4);
    rig_free(r);
}

static void test_shutdown_gives_the_keys_back(void)
{
    struct rig *r = rig_new();
    char reply[KS_REPLY_LEN];
    CHECK(on(r, "drive", reply));
    ks_daemon_shutdown(&r->d);
    CHECK(fake_analog_count(&r->board, 0) == 0 && r->pads_closed == 1);
    rig_free(r);
}

int main(void)
{
    test_on_puts_keys_in_analog_mode_and_off_restores();
    test_axes_reach_the_pad();
    test_unknown_and_broken_presets();
    test_file_gate_follows_the_file();
    test_reopening_the_gate_forgets_held_axes();
    test_switching_on_resets_a_stale_gate_file();
    test_manual_gate_overrides();
    test_game_events_switch_the_preset();
    test_a_manual_preset_survives_a_game_quit();
    test_recover_restores_keys_left_by_a_dead_daemon();
    test_board_refusing_is_reported_not_fatal();
    test_handle_parses_commands();
    test_status_lists_presets_and_keys();
    test_switching_the_same_preset_on_again_keeps_its_game();
    test_a_stale_gate_file_closes_the_gate();
    test_no_joystick_and_no_uinput();
    test_replug();
    test_replug_keeps_a_manual_gate();
    test_shutdown_gives_the_keys_back();
    return check_result("test_daemon");
}

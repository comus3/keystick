/* daemon: the logic of the keystick daemon, without any device or socket of its own.
 *
 * States: off (nothing open, nothing changed on the board) -> on (keys in analog mode, the
 * controller exists). With a gated preset the controller stays but the keys go back to typing
 * whenever the gate is closed (for games where the same keys must type on foot and be analog in
 * a vehicle). Everything it touches comes through struct ks_world, so tests drive it with a fake
 * board, fake devices and a fake clock. */
#ifndef KS_DAEMON_H
#define KS_DAEMON_H

#include <stdbool.h>

#include "board.h"
#include "config.h"
#include "mixer.h"
#include "pad.h"
#include "preset.h"
#include "source.h"

#define KS_GATE_STALE 4.0 /* seconds without a heartbeat before a file gate counts as closed */
#define KS_TICK_MS 250    /* housekeeping period while on (gate file, unplug check) */
#define KS_REPLUG_PROBE 1.0
#define KS_REPLUG_SETTLE 0.5 /* let the board finish enumerating before talking to it */

struct ks_world {
    void *ctx;
    ks_link_open_fn link_open;                               /* called with ctx */
    bool (*find)(void *ctx, struct ks_devs *out);            /* the board's input nodes */
    void (*close_devs)(void *ctx, struct ks_devs *devs);
    bool (*joy_present)(void *ctx, const struct ks_devs *devs); /* its node still exists */
    struct ks_pad *(*pad_open)(void *ctx, char *err, size_t errlen);
    double (*mono)(void *ctx);                               /* seconds, never goes back */
    double (*wall)(void *ctx);                               /* seconds since the epoch */
    void (*sleep)(void *ctx, double seconds);
    void (*log)(void *ctx, const char *line);
};

enum ks_tristate { KS_UNKNOWN = -1, KS_NO = 0, KS_YES = 1 };

struct ks_daemon {
    struct ks_world world;
    const struct ks_config *cfg;
    struct ks_board board;
    bool on;
    struct ks_preset preset;
    struct ks_mixer mixer;
    struct ks_pad *pad;
    struct ks_devs devs;
    enum ks_tristate gate_open;
    enum ks_tristate gate_manual; /* control override; KS_UNKNOWN = follow the preset's gate */
    bool analog_live;             /* keys are in analog mode on the board right now */
    bool waiting;                 /* the board went away: waiting for it to come back */
    double next_probe;
    bool has_game;
    char by_game[128];            /* game key that switched the preset on */
    char error[KS_BOARD_ERR];
};

void ks_daemon_init(struct ks_daemon *d, const struct ks_world *world, const struct ks_config *cfg);
/* A previous daemon died with keys still in analog mode: give them back. */
void ks_daemon_recover(struct ks_daemon *d);
/* Replies are "ok" or "error: ..." in a buffer of KS_REPLY_LEN. */
#define KS_REPLY_LEN 512
void ks_daemon_on(struct ks_daemon *d, const char *ident, const char *by_game, char reply[KS_REPLY_LEN]);
void ks_daemon_off(struct ks_daemon *d);
void ks_daemon_set_gate(struct ks_daemon *d, enum ks_tristate value, char reply[KS_REPLY_LEN]);
/* JSON, to be freed. NULL when out of memory. */
char *ks_daemon_status(struct ks_daemon *d);
/* One control line -> its reply, to be freed. NULL when out of memory. */
char *ks_daemon_handle(struct ks_daemon *d, const char *line);
/* "game.start" / "game.quit" announced for a game key. */
void ks_daemon_game_event(struct ks_daemon *d, const char *topic, const char *key);

/* What was read from the board's nodes. */
void ks_daemon_input(struct ks_daemon *d, const struct ks_input *in);
/* A node could not be read any more. */
void ks_daemon_lost(struct ks_daemon *d);
/* After inputs or at least every KS_TICK_MS while on: gate, unplug, controller update. */
void ks_daemon_tick(struct ks_daemon *d);
void ks_daemon_shutdown(struct ks_daemon *d);

#endif

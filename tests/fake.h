/* fake.h: a pretend board for the tests (the firmware side of the A9 commands used), with a
 * record of everything that was sent to it. */
#ifndef KS_TEST_FAKE_H
#define KS_TEST_FAKE_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "fw.h"

#define FAKE_PROFILES 4
#define FAKE_LOG 256

struct fake_board {
    unsigned profile;                        /* current profile */
    unsigned mode;                           /* game controller mode byte */
    bool refuse;                             /* the board says no to every mode change */
    bool absent;                             /* not on the cable */
    int opens_left;                          /* > 0: becomes absent after that many opens */
    bool count_opens;
    unsigned char adv[FAKE_PROFILES][KS_MAX_KEYS];  /* per key: advance mode nibble */
    unsigned char data[FAKE_PROFILES][KS_MAX_KEYS]; /* per key: slot */
    unsigned char log[FAKE_LOG];             /* command byte of every request */
    size_t log_len;
    int open_links;
};

struct fake_link {
    struct ks_link base;
    struct fake_board *board;
};

/* Key index at a matrix position, or -1. */
static inline int fake_key_at(unsigned row, unsigned col)
{
    for (size_t i = 0; i < ks_keymap_len; i++) {
        if (ks_keymap[i].row == row && ks_keymap[i].col == col) {
            return (int)i;
        }
    }
    return -1;
}

static inline bool fake_request(struct ks_link *link, const uint8_t req[KS_REPORT_LEN],
                                uint8_t reply[KS_REPORT_LEN], char err[KS_BOARD_ERR])
{
    struct fake_board *w = ((struct fake_link *)link)->board;
    (void)err;
    if (!ks_fw_allowed(req, KS_REPORT_LEN)) {
        abort(); /* the code under test must never even try */
    }
    if (w->log_len < FAKE_LOG) {
        w->log[w->log_len++] = req[1];
    }
    memset(reply, 0, KS_REPORT_LEN);
    reply[0] = req[0];
    reply[1] = req[1];
    if (req[1] == KS_AMC_GET_PROFILES_INFO) {
        reply[2] = (uint8_t)w->profile;
        reply[3] = 3;
    } else if (req[1] == KS_AMC_GET_GAME_CONTROLLER_MODE) {
        reply[3] = (uint8_t)w->mode;
    } else if (req[1] == KS_AMC_GET_PROFILE_RAW) {
        unsigned off = (unsigned)req[3] | ((unsigned)req[4] << 8);
        unsigned cell = (off - 4) / 4;
        int key = fake_key_at(cell / ks_matrix_cols, cell % ks_matrix_cols);
        if (key >= 0 && req[2] < FAKE_PROFILES) {
            reply[8] = (uint8_t)(w->adv[req[2]][key] << 4);
            reply[9] = w->data[req[2]][key];
        }
    } else if (req[1] == KS_AMC_SET_ADVANCE_MODE) {
        int key = fake_key_at(req[4], req[5]);
        if (w->refuse || key < 0 || req[2] >= FAKE_PROFILES) {
            reply[2] = 1;
        } else if (req[3] == KS_ADV_GAME_CONTROLLER) {
            w->adv[req[2]][key] = KS_AKM_GAMEPAD;
            w->data[req[2]][key] = req[6];
        } else {
            w->adv[req[2]][key] = 0;
            w->data[req[2]][key] = 0;
        }
    }
    return true;
}

static inline void fake_close(struct ks_link *link)
{
    ((struct fake_link *)link)->board->open_links--;
    free(link);
}

/* A ks_link_open_fn: ctx is the struct fake_board. */
static inline struct ks_link *fake_open(void *ctx)
{
    struct fake_board *w = ctx;
    if (w->absent) {
        return NULL;
    }
    if (w->count_opens && --w->opens_left <= 0) {
        w->absent = true;
    }
    struct fake_link *l = calloc(1, sizeof *l);
    if (l == NULL) {
        return NULL;
    }
    l->base.request = fake_request;
    l->base.close = fake_close;
    l->board = w;
    w->open_links++;
    return &l->base;
}

/* How many keys are in gamepad mode on a profile. */
static inline int fake_analog_count(const struct fake_board *w, unsigned profile)
{
    int n = 0;
    for (size_t i = 0; i < KS_MAX_KEYS; i++) {
        n += w->adv[profile][i] == KS_AKM_GAMEPAD ? 1 : 0;
    }
    return n;
}

/* The slot a key is on, or -1 when it is a plain key. */
static inline int fake_slot(const struct fake_board *w, unsigned profile, const char *key)
{
    int k = ks_key_index(key);
    return k >= 0 && w->adv[profile][k] == KS_AKM_GAMEPAD ? w->data[profile][k] : -1;
}

#endif

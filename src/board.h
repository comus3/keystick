/* board: putting keys into analog (gamepad) mode on the board and giving them back, RAM only.
 *
 * Tracks which keys this tool switched, with what was there before, so they can be restored.
 * A journal on disk survives a crash of the daemon: the next start restores from it. A board
 * power cycle restores everything by itself (the changes only ever live in the board's RAM). */
#ifndef KS_BOARD_H
#define KS_BOARD_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fw.h"

#define KS_BOARD_ERR 200

/* One open conversation with the board's config interface. */
struct ks_link {
    /* One request, its reply. false with a reason when the board does not answer. */
    bool (*request)(struct ks_link *link, const uint8_t req[KS_REPORT_LEN], uint8_t reply[KS_REPORT_LEN],
                    char err[KS_BOARD_ERR]);
    void (*close)(struct ks_link *link);
};

/* NULL = the board is not there. */
typedef struct ks_link *(*ks_link_open_fn)(void *ctx);

struct ks_applied {
    bool used;
    unsigned profile, row, col;
    unsigned prev_adv, prev_data; /* what the key was before this tool changed it */
};

struct ks_board {
    ks_link_open_fn open;
    void *ctx;
    char journal[PATH_MAX]; /* "" = no journal */
    struct ks_applied applied[KS_MAX_KEYS]; /* by key index */
};

struct ks_board_info {
    struct ks_profiles_info profiles;
    struct ks_fw_mode mode;
    struct ks_curve curve;
};

void ks_board_init(struct ks_board *b, ks_link_open_fn open, void *ctx, const char *journal);
/* true when a previous run left keys switched. */
bool ks_board_load_journal(struct ks_board *b);
bool ks_board_info(struct ks_board *b, struct ks_board_info *out, char err[KS_BOARD_ERR]);
/* slots[key] = firmware axis slot or -1. Keys no longer wanted are restored first. */
bool ks_board_apply(struct ks_board *b, const int slots[KS_MAX_KEYS], char err[KS_BOARD_ERR]);
/* Gives every switched key back. Without a board there is nothing to give back (RAM only). */
bool ks_board_restore(struct ks_board *b, char err[KS_BOARD_ERR]);
/* The board was power cycled: nothing of ours is left on it. */
void ks_board_forget(struct ks_board *b);
size_t ks_board_applied_count(const struct ks_board *b);

#endif

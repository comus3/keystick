/* Board apply / restore against the pretend board. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "board.h"
#include "check.h"
#include "fake.h"

static char tmpdir[64];
static char journal[96];

static void slots_clear(int slots[KS_MAX_KEYS])
{
    for (int i = 0; i < KS_MAX_KEYS; i++) {
        slots[i] = -1;
    }
}

static bool journal_exists(void)
{
    return access(journal, F_OK) == 0;
}

static void test_apply_then_restore_leaves_board_as_found(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    slots[ks_key_index("a")] = 0;
    CHECK(ks_board_apply(&b, slots, err));
    CHECK(fake_analog_count(&w, 0) == 2 && fake_slot(&w, 0, "w") == 5 && fake_slot(&w, 0, "a") == 0);
    CHECK(journal_exists() && ks_board_applied_count(&b) == 2);
    /* the journal names exactly those keys */
    static struct ks_board reader;
    ks_board_init(&reader, fake_open, &w, journal);
    CHECK(ks_board_load_journal(&reader) && ks_board_applied_count(&reader) == 2);
    CHECK(reader.applied[ks_key_index("w")].used && reader.applied[ks_key_index("a")].used);
    CHECK(ks_board_restore(&b, err));
    CHECK(fake_analog_count(&w, 0) == 0 && !journal_exists());
    CHECK(w.open_links == 0);
}

static void test_restore_puts_back_a_key_that_was_already_analog(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    w.profile = 2;
    w.adv[2][ks_key_index("w")] = KS_AKM_GAMEPAD; /* factory profile 3: W = left stick up */
    w.data[2][ks_key_index("w")] = 3;
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(ks_board_apply(&b, slots, err));
    CHECK(fake_slot(&w, 2, "w") == 5);
    CHECK(ks_board_restore(&b, err));
    CHECK(fake_slot(&w, 2, "w") == 3);
}

static void test_apply_changes_set_and_drops_unwanted_keys(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    slots[ks_key_index("a")] = 0;
    CHECK(ks_board_apply(&b, slots, err));
    slots_clear(slots);
    slots[ks_key_index("w")] = 3;
    CHECK(ks_board_apply(&b, slots, err));
    CHECK(fake_analog_count(&w, 0) == 1 && fake_slot(&w, 0, "w") == 3);
    CHECK(ks_board_restore(&b, err));
    CHECK(fake_analog_count(&w, 0) == 0);
}

/* Applying twice must remember what the key was before the FIRST change, not our own mode. */
static void test_reapply_keeps_the_original_state(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    w.adv[0][ks_key_index("w")] = KS_AKM_GAMEPAD;
    w.data[0][ks_key_index("w")] = 3;
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(ks_board_apply(&b, slots, err) && ks_board_apply(&b, slots, err));
    CHECK(ks_board_restore(&b, err));
    CHECK(fake_slot(&w, 0, "w") == 3);
}

static void test_journal_lets_a_new_daemon_restore(void)
{
    static struct fake_board w;
    static struct ks_board b1;
    static struct ks_board b2;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    ks_board_init(&b1, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(ks_board_apply(&b1, slots, err));
    ks_board_init(&b2, fake_open, &w, journal);
    CHECK(ks_board_load_journal(&b2));
    CHECK(ks_board_restore(&b2, err));
    CHECK(fake_analog_count(&w, 0) == 0 && !journal_exists());
    CHECK(!ks_board_load_journal(&b2));
}

static void test_a_damaged_journal_is_ignored(void)
{
    static struct fake_board w;
    static struct ks_board b;
    static const char *const junk[] = {"", "not json", "[1, 2]", "{\"w\": [0, 1]}", "{\"nokey\": [0, 1, 2, 0, 0]}",
                                       "{\"w\": [0, 1, 2, 0, 999]}", "{\"w\": \"x\"}"};
    memset(&w, 0, sizeof w);
    for (size_t i = 0; i < sizeof junk / sizeof junk[0]; i++) {
        FILE *f = fopen(journal, "w");
        CHECK(f != NULL);
        if (f != NULL) {
            (void)fputs(junk[i], f);
            (void)fclose(f);
        }
        ks_board_init(&b, fake_open, &w, journal);
        CHECK(!ks_board_load_journal(&b));
        CHECK(ks_board_applied_count(&b) == 0);
    }
    (void)unlink(journal);
}

static void test_xinput_mode_and_missing_board_are_errors(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    w.mode = 1;
    ks_board_init(&b, fake_open, &w, NULL);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(!ks_board_apply(&b, slots, err) && strstr(err, "XInput") != NULL);
    CHECK(fake_analog_count(&w, 0) == 0 && w.open_links == 0);
    w.mode = 0;
    w.absent = true;
    err[0] = '\0';
    CHECK(!ks_board_apply(&b, slots, err) && strstr(err, "not found") != NULL);
    struct ks_board_info info;
    CHECK(!ks_board_info(&b, &info, err));
}

static void test_restore_without_board_forgets(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    w.count_opens = true;
    w.opens_left = 1; /* one open works, then the board is unplugged */
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(ks_board_apply(&b, slots, err));
    CHECK(ks_board_restore(&b, err)); /* RAM-only changes are gone anyway */
    CHECK(ks_board_applied_count(&b) == 0 && !journal_exists());
}

static void test_refusal_is_an_error_and_nothing_is_recorded(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    w.refuse = true;
    ks_board_init(&b, fake_open, &w, journal);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    CHECK(!ks_board_apply(&b, slots, err) && strstr(err, "refused") != NULL);
    CHECK(ks_board_applied_count(&b) == 0 && !journal_exists() && w.open_links == 0);
    slots[ks_key_index("w")] = 12; /* not an axis half: never sent */
    w.refuse = false;
    CHECK(!ks_board_apply(&b, slots, err));
    CHECK(fake_analog_count(&w, 0) == 0);
}

static void test_never_sends_anything_but_reads_and_set_advance(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    int slots[KS_MAX_KEYS];
    memset(&w, 0, sizeof w);
    ks_board_init(&b, fake_open, &w, NULL);
    slots_clear(slots);
    slots[ks_key_index("w")] = 5;
    slots[ks_key_index("s")] = 11;
    CHECK(ks_board_apply(&b, slots, err));
    CHECK(ks_board_restore(&b, err));
    CHECK(w.log_len > 0);
    for (size_t i = 0; i < w.log_len; i++) {
        CHECK(w.log[i] == 0x10 || w.log[i] == 0x12 || w.log[i] == 0x15 || w.log[i] == 0x22);
    }
}

static void test_info(void)
{
    static struct fake_board w;
    static struct ks_board b;
    char err[KS_BOARD_ERR] = "";
    struct ks_board_info info;
    memset(&w, 0, sizeof w);
    w.profile = 1;
    w.mode = 2;
    ks_board_init(&b, fake_open, &w, NULL);
    CHECK(ks_board_info(&b, &info, err));
    CHECK(info.profiles.current == 1 && info.profiles.count == 3 && !info.mode.xinput && info.mode.typing);
    CHECK(w.open_links == 0);
}

int main(void)
{
    (void)snprintf(tmpdir, sizeof tmpdir, "/tmp/keystick-test-XXXXXX");
    if (mkdtemp(tmpdir) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    (void)snprintf(journal, sizeof journal, "%s/j.json", tmpdir);
    test_apply_then_restore_leaves_board_as_found();
    test_restore_puts_back_a_key_that_was_already_analog();
    test_apply_changes_set_and_drops_unwanted_keys();
    test_reapply_keeps_the_original_state();
    test_journal_lets_a_new_daemon_restore();
    test_a_damaged_journal_is_ignored();
    test_xinput_mode_and_missing_board_are_errors();
    test_restore_without_board_forgets();
    test_refusal_is_an_error_and_nothing_is_recorded();
    test_never_sends_anything_but_reads_and_set_advance();
    test_info();
    (void)unlink(journal);
    (void)rmdir(tmpdir);
    return check_result("test_board");
}

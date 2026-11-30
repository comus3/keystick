/* Firmware packets, shaping, presets, the mixer, key names. */
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "fw.h"
#include "mixer.h"
#include "pad.h"
#include "preset.h"
#include "shape.h"
#include "source.h"

#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)

static const char DRIVE[] = "[analog]\na = \"lx-\"\nd = \"lx+\"\nw = \"rt\"\ns = \"lt\"\n"
                            "[buttons]\na = \"enter\"\nup = \"up\"\n"
                            "[shape]\ndeadzone = 0.0\nfull_at = 1.0\n";

static bool parse(const char *text, struct ks_preset *p, char err[KS_ERR_LEN])
{
    struct toml_doc doc;
    bool ok = toml_parse(text, &doc);
    if (ok) {
        ok = ks_preset_parse("x", &doc, p, err);
    } else {
        (void)snprintf(err, KS_ERR_LEN, "%s", doc.error);
    }
    toml_free(&doc);
    return ok;
}

/* -- firmware packets ----------------------------------------------------------------------- */

static void test_slots_match_firmware_enum(void)
{
    CHECK(KS_SLOT_X_NEG == 0 && KS_SLOT_X_POS == 1 && KS_SLOT_Y_NEG == 3 && KS_SLOT_Z_POS == 5);
    CHECK(KS_SLOT_RZ_POS == 11 && KS_GC_MAX == 12);
}

static void test_set_gamepad_packet(void)
{
    int w = ks_key_index("W");
    CHECK(w >= 0);
    unsigned row = ks_keymap[w].row;
    unsigned col = ks_keymap[w].col;
    uint8_t p[KS_REPORT_LEN];
    uint8_t zero[KS_REPORT_LEN] = {0};
    CHECK(ks_fw_set_gamepad(p, 0, row, col, 5));
    const uint8_t want[7] = {0xA9, 0x15, 0, 2, (uint8_t)row, (uint8_t)col, 5};
    CHECK(memcmp(p, want, 7) == 0 && memcmp(p + 7, zero, KS_REPORT_LEN - 7) == 0);
    ks_fw_clear(p, 2, row, col);
    const uint8_t want_clear[7] = {0xA9, 0x15, 2, 0, (uint8_t)row, (uint8_t)col, 0};
    CHECK(memcmp(p, want_clear, 7) == 0);
    memset(p, 0x55, sizeof p);
    CHECK(!ks_fw_set_gamepad(p, 0, row, col, 13)); /* buttons / out of range are never built */
    CHECK(!ks_fw_set_gamepad(p, 0, row, col, 12));
    CHECK(p[0] == 0x55);
}

static void test_key_config_offset_and_parse(void)
{
    int w = ks_key_index("w");
    unsigned row = ks_keymap[w].row;
    unsigned col = ks_keymap[w].col;
    unsigned off = 4 + 4 * (row * ks_matrix_cols + col);
    uint8_t p[KS_REPORT_LEN];
    ks_fw_get_key_config(p, 1, row, col);
    const uint8_t want[6] = {0xA9, 0x12, 1, (uint8_t)(off & 255), (uint8_t)(off >> 8), 4};
    CHECK(memcmp(p, want, 6) == 0);
    /* a live read of the factory profile 3 */
    uint8_t reply[KS_REPORT_LEN] = {0xA9, 0x12, 0, 0, 0, 0, 0x00, 0x00, 0x40, 0x03};
    struct ks_key_config k = ks_fw_parse_key_config(reply);
    CHECK(k.adv_mode == KS_AKM_GAMEPAD && k.data == 3);
}

static void test_persisting_and_unknown_commands_are_refused(void)
{
    static const uint8_t bad[] = {0x11, 0x13, 0x14, 0x16, 0x1E, 0x1F, 0x21, 0x23, 0x30, 0x40, 0x41};
    for (size_t i = 0; i < sizeof bad; i++) {
        uint8_t p[3] = {0xA9, bad[i], 0};
        CHECK(!ks_fw_allowed(p, sizeof p));
    }
    static const uint8_t good[] = {0x01, 0x10, 0x12, 0x15, 0x20, 0x22};
    for (size_t i = 0; i < sizeof good; i++) {
        uint8_t p[3] = {0xA9, good[i], 0};
        CHECK(ks_fw_allowed(p, sizeof p));
    }
    /* every command byte: only the six above pass */
    int allowed = 0;
    for (unsigned c = 0; c < 256; c++) {
        uint8_t p[2] = {0xA9, (uint8_t)c};
        allowed += ks_fw_allowed(p, 2) ? 1 : 0;
    }
    CHECK(allowed == 6);
}

static void test_non_analog_groups_are_refused(void)
{
    static const uint8_t a[] = {0xA8, 0x02};
    static const uint8_t b[] = {0x09, 0x03};
    static const uint8_t c[] = {0xAA, 0x00};
    static const uint8_t d[] = {0x07, 0x03, 0x02};
    static const uint8_t e[] = {0xA9};
    CHECK(!ks_fw_allowed(a, sizeof a) && !ks_fw_allowed(b, sizeof b) && !ks_fw_allowed(c, sizeof c));
    CHECK(!ks_fw_allowed(d, sizeof d) && !ks_fw_allowed(e, sizeof e) && !ks_fw_allowed(e, 0));
}

static void test_reply_parsers(void)
{
    uint8_t r[KS_REPORT_LEN] = {0xA9, 0x10, 2, 3, 0x34, 0x12};
    struct ks_profiles_info p = ks_fw_parse_profiles_info(r);
    CHECK(p.current == 2 && p.count == 3 && p.size == 0x1234);
    uint8_t m[KS_REPORT_LEN] = {0xA9, 0x22, 0, 3};
    CHECK(ks_fw_parse_mode(m).xinput && ks_fw_parse_mode(m).typing);
    m[3] = 2;
    CHECK(!ks_fw_parse_mode(m).xinput && ks_fw_parse_mode(m).typing);
    uint8_t c[KS_REPORT_LEN] = {0xA9, 0x20, 1, 2, 3, 4, 5, 6, 7, 8};
    struct ks_curve cv = ks_fw_parse_curve(c);
    CHECK(cv.point[0][0] == 1 && cv.point[0][1] == 2 && cv.point[3][0] == 7 && cv.point[3][1] == 8);
    CHECK(ks_fw_ok(m) && !ks_fw_ok(c));
}

/* -- shaping -------------------------------------------------------------------------------- */

static void test_shape_deadzone_saturation_gamma(void)
{
    struct ks_shape s = {0.1, 0.9, 1.0};
    CHECK(ks_shape_apply(&s, 0.05) == 0.0 && ks_shape_apply(&s, 0.95) == 1.0);
    CHECK(NEAR(ks_shape_apply(&s, 0.5), 0.5));
    struct ks_shape g = {0.0, 1.0, 2.0};
    CHECK(NEAR(ks_shape_apply(&g, 0.5), 0.25));
    struct ks_shape bad = {0.5, 0.4, 1.0};
    const char *why = NULL;
    CHECK(!ks_shape_valid(&bad, &why) && why != NULL);
    struct ks_shape steep = {0.0, 1.0, 9.0};
    CHECK(!ks_shape_valid(&steep, NULL));
    struct ks_shape def = KS_SHAPE_DEFAULT;
    CHECK(ks_shape_valid(&def, &why) && why == NULL);
}

static void test_slew_limits_rate(void)
{
    struct ks_slew s;
    ks_slew_init(&s, 2.0);
    CHECK(ks_slew_step(&s, 1.0, 0.0) == 1.0); /* first sample is taken as is */
    CHECK(NEAR(ks_slew_step(&s, -1.0, 0.25), 0.5));
    struct ks_slew off;
    ks_slew_init(&off, 0.0);
    CHECK(ks_slew_step(&off, 0.7, 1.0) == 0.7);
}

/* -- presets -------------------------------------------------------------------------------- */

static void test_preset_parse_and_slots(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(parse(DRIVE, &p, err));
    int slots[KS_MAX_KEYS];
    ks_preset_slots(&p, slots);
    CHECK(slots[ks_key_index("a")] == 0 && slots[ks_key_index("d")] == 1);
    CHECK(slots[ks_key_index("w")] == 5 && slots[ks_key_index("s")] == 11);
    int used = 0;
    for (int i = 0; i < KS_MAX_KEYS; i++) {
        used += slots[i] >= 0 ? 1 : 0;
    }
    CHECK(used == 4);
    CHECK(p.gate == KS_GATE_ALWAYS);
    CHECK(p.button_key[KS_B_A] == ks_key_index("enter") && p.button_key[KS_B_UP] == ks_key_index("up"));
    CHECK(p.button_key[KS_B_B] == -1);
    CHECK(strcmp(p.name, "x") == 0 && strcmp(p.ident, "x") == 0);
}

static void test_bad_presets_are_rejected(void)
{
    static const char *const bad[] = {
        "[analog]\n",
        "[analog]\nnokey = \"lx-\"\n",
        "[analog]\na = \"throttle\"\n",
        "[analog]\na = \"rt\"\nd = \"rt\"\n",
        "[analog]\na = \"lx-\"\n[buttons]\na = \"a\"\n",
        "[analog]\na = \"lx-\"\n[buttons]\nturbo = \"q\"\n",
        "[analog]\na = \"lx-\"\n[gate]\nmode = \"file\"\n",
        "[analog]\na = \"lx-\"\n[shape]\ngamma = 9\n",
        "[analog]\na = \"lx-\"\n[shape.nope]\ngamma = 1\n",
        /* more than the Python tests had */
        "[analog]\na = 1\n",
        "[analog]\na = \"lx-\"\n[buttons]\na = \"nokey\"\n",
        "[analog]\na = \"lx-\"\n[gate]\nmode = \"sometimes\"\n",
        "[analog]\na = \"lx-\"\n[steer]\nslew = -1\n",
        "[analog]\na = \"lx-\"\n[steer]\nslew = \"fast\"\n",
        "[analog]\na = \"lx-\"\n[shape]\ndeadzone = 0.95\n",
        "[analog]\na = \"lx-\"\n[shape.lx]\nfull_at = 0.01\n",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        struct ks_preset p;
        char err[KS_ERR_LEN] = "";
        CHECK(!parse(bad[i], &p, err));
        CHECK(err[0] != '\0');
    }
}

static void test_shapes_and_gate(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(setenv("KS_TEST_DIR", "/tmp/ks", 1) == 0 && setenv("KS_TEST_NAME", "g", 1) == 0);
    CHECK(parse("name = \"N\"\n[analog]\na = \"lx-\"\nw = \"rt\"\n[shape]\nfull_at = 0.8\n[shape.lx]\ngamma = 1.3\n"
                "[steer]\nslew = 4\n[gate]\nmode = \"file\"\nfile = \"$KS_TEST_DIR/sub/${KS_TEST_NAME}.gate\"\n",
                &p, err));
    CHECK(strcmp(p.name, "N") == 0);
    CHECK(p.gate == KS_GATE_FILE && strcmp(p.gate_file, "/tmp/ks/sub/g.gate") == 0);
    CHECK(p.slew == 4.0);
    CHECK(p.shape[KS_G_LX].gamma == 1.3 && p.shape[KS_G_LX].full_at == 0.8 && p.shape[KS_G_LX].deadzone == 0.04);
    CHECK(p.shape[KS_G_RT].gamma == 1.0 && p.shape[KS_G_RT].full_at == 0.8);
}

static void test_expand_path(void)
{
    char out[PATH_MAX];
    CHECK(setenv("HOME", "/home/u", 1) == 0 && setenv("KS_V", "val", 1) == 0);
    ks_expand_path("~/x/$KS_V/${KS_V}y/$KS_UNSET_VAR/~", out);
    CHECK(strcmp(out, "/home/u/x/val/valy/$KS_UNSET_VAR/~") == 0);
    ks_expand_path("plain", out);
    CHECK(strcmp(out, "plain") == 0);
    ks_expand_path("", out);
    CHECK(out[0] == '\0');
    ks_expand_path("~other/x", out);
    CHECK(strcmp(out, "~other/x") == 0);
}

static void test_shipped_presets_load(void)
{
    const char *examples = getenv("KEYSTICK_EXAMPLES");
    char dir[PATH_MAX];
    CHECK(examples != NULL);
    (void)snprintf(dir, sizeof dir, "%s/presets", examples != NULL ? examples : ".");
    struct ks_preset_set set;
    ks_preset_load_all(dir, &set);
    CHECK(set.bad_count == 0);
    for (size_t i = 0; i < set.bad_count; i++) {
        (void)fprintf(stderr, "%s: %s\n", set.bad[i].ident, set.bad[i].error);
    }
    CHECK(ks_preset_find(&set, "drive") != NULL && ks_preset_find(&set, "stick") != NULL);
    CHECK(ks_preset_find(&set, "gated-drive") != NULL);
    CHECK(ks_preset_find(&set, "nope") == NULL && ks_preset_bad_reason(&set, "nope") == NULL);
    const struct ks_preset *drive = ks_preset_find(&set, "drive");
    CHECK(drive != NULL && strcmp(drive->name, "Driving") == 0 && drive->shape[KS_G_LX].gamma == 1.3);
    ks_preset_set_free(&set);
    ks_preset_load_all("/nonexistent/keystick", &set);
    CHECK(set.good_count == 0 && set.bad_count == 0);
    ks_preset_set_free(&set);
}

/* -- mixer ---------------------------------------------------------------------------------- */

static void test_mixer_drive(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(parse(DRIVE, &p, err));
    static struct ks_mixer m;
    ks_mixer_init(&m, &p);
    ks_mixer_set_axis(&m, KS_AX_X, -127);
    ks_mixer_set_axis(&m, KS_AX_Z, 64);
    ks_mixer_set_axis(&m, KS_AX_RZ, 127);
    struct ks_state st = ks_mixer_state(&m, 0.0);
    CHECK(NEAR(st.lx, -1.0) && NEAR(st.rt, 64.0 / 127.0) && st.lt == 1.0);
    CHECK(st.ly == 0.0 && st.buttons == 0);
    ks_mixer_set_key(&m, ks_key_index("enter"), true);
    ks_mixer_set_key(&m, ks_key_index("q"), true);
    CHECK(ks_mixer_state(&m, 0.0).buttons == (UINT32_C(1) << KS_B_A));
    ks_mixer_set_key(&m, ks_key_index("enter"), false);
    CHECK(ks_mixer_state(&m, 0.0).buttons == 0);
    ks_mixer_set_key(&m, -1, true); /* a key the board does not have */
    ks_mixer_set_axis(&m, KS_AX_X, 9999);
    CHECK(NEAR(ks_mixer_state(&m, 0.0).lx, 1.0));
    struct ks_state n = ks_mixer_neutral(&m);
    CHECK(n.lx == 0.0 && n.rt == 0.0 && n.lt == 0.0 && n.buttons == 0);
}

static void test_mixer_ignores_halves_the_preset_does_not_use(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(parse(DRIVE, &p, err));
    static struct ks_mixer m;
    ks_mixer_init(&m, &p);
    ks_mixer_set_axis(&m, KS_AX_Z, -127); /* negative Z is not the throttle */
    ks_mixer_set_axis(&m, KS_AX_Y, 127);  /* no key drives the Y axis in this preset */
    struct ks_state st = ks_mixer_state(&m, 0.0);
    CHECK(st.rt == 0.0 && st.ly == 0.0);
}

static void test_mixer_stick_up_is_negative(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(parse("[analog]\nw = \"ly-\"\ns = \"ly+\"\n[shape]\ndeadzone = 0\nfull_at = 1\n", &p, err));
    static struct ks_mixer m;
    ks_mixer_init(&m, &p);
    ks_mixer_set_axis(&m, KS_AX_Y, -127); /* the firmware reports "up" as negative Y */
    CHECK(NEAR(ks_mixer_state(&m, 0.0).ly, -1.0));
}

static void test_mixer_slew_and_shape(void)
{
    struct ks_preset p;
    char err[KS_ERR_LEN];
    CHECK(parse("[analog]\na = \"lx-\"\nd = \"lx+\"\n[shape]\ndeadzone = 0\nfull_at = 1\n[shape.lx]\ngamma = 2\n"
                "[steer]\nslew = 2\n",
                &p, err));
    static struct ks_mixer m;
    ks_mixer_init(&m, &p);
    ks_mixer_set_axis(&m, KS_AX_X, 127);
    CHECK(NEAR(ks_mixer_state(&m, 0.0).lx, 1.0));
    ks_mixer_set_axis(&m, KS_AX_X, -127);
    CHECK(NEAR(ks_mixer_state(&m, 0.25).lx, 0.5));
    ks_mixer_set_axis(&m, KS_AX_X, 64);
    (void)ks_mixer_neutral(&m);
    CHECK(ks_mixer_state(&m, 100.0).lx == 0.0); /* neutral forgets the held axis */
    ks_mixer_set_axis(&m, KS_AX_X, 64);
    double want = (64.0 / 127.0) * (64.0 / 127.0);
    CHECK(NEAR(ks_mixer_state(&m, 200.0).lx, want));
}

/* -- controller values ---------------------------------------------------------------------- */

static void test_pad_values(void)
{
    CHECK(ks_pad_stick_value(-1.0) == -32767 && ks_pad_stick_value(1.0) == 32767 && ks_pad_stick_value(0.0) == 0);
    CHECK(ks_pad_stick_value(5.0) == 32767 && ks_pad_stick_value(-5.0) == -32767);
    CHECK(ks_pad_trigger_value(64.0 / 127.0) == 129); /* round(64 / 127 * 255) */
    CHECK(ks_pad_trigger_value(1.0) == 255 && ks_pad_trigger_value(-1.0) == 0 && ks_pad_trigger_value(2.0) == 255);
}

/* -- key names ------------------------------------------------------------------------------ */

static void test_every_board_key_has_an_evdev_code(void)
{
    static bool produced[KS_MAX_KEYS];
    for (unsigned code = 0; code < KEY_MAX; code++) {
        int k = ks_key_from_evdev(code);
        if (k >= 0 && k < KS_MAX_KEYS) {
            CHECK(!produced[k]); /* one code per key */
            produced[k] = true;
        }
    }
    CHECK(ks_keymap_len <= KS_MAX_KEYS);
    for (size_t i = 0; i < ks_keymap_len; i++) {
        const char *n = ks_keymap[i].name;
        /* firmware-only keys send no key code */
        bool firmware_only = strcmp(n, "fn") == 0 || strcmp(n, "rgb") == 0 || strcmp(n, "cortana") == 0;
        CHECK(produced[i] == !firmware_only);
        if (produced[i] == firmware_only) {
            (void)fprintf(stderr, "key %s\n", n);
        }
    }
    CHECK(ks_key_from_evdev(KEY_A) == ks_key_index("a") && ks_key_from_evdev(KEY_KPASTERISK) == ks_key_index("kpstar"));
    CHECK(ks_key_from_evdev(KEY_F5) == ks_key_index("f5") && ks_key_from_evdev(KEY_1) == ks_key_index("1"));
    CHECK(ks_key_from_evdev(KEY_LEFTMETA) == ks_key_index("lgui") && ks_key_from_evdev(KEY_MUTE) == -1);
    CHECK(ks_axis_from_evdev(ABS_X) == KS_AX_X && ks_axis_from_evdev(ABS_RZ) == KS_AX_RZ);
    CHECK(ks_axis_from_evdev(ABS_HAT0X) == -1);
    CHECK(ks_key_index("W") == ks_key_index("w") && ks_key_index("nokey") == -1);
}

int main(void)
{
    test_slots_match_firmware_enum();
    test_set_gamepad_packet();
    test_key_config_offset_and_parse();
    test_persisting_and_unknown_commands_are_refused();
    test_non_analog_groups_are_refused();
    test_reply_parsers();
    test_shape_deadzone_saturation_gamma();
    test_slew_limits_rate();
    test_preset_parse_and_slots();
    test_bad_presets_are_rejected();
    test_shapes_and_gate();
    test_expand_path();
    test_shipped_presets_load();
    test_mixer_drive();
    test_mixer_ignores_halves_the_preset_does_not_use();
    test_mixer_stick_up_is_negative();
    test_mixer_slew_and_shape();
    test_pad_values();
    test_every_board_key_has_an_evdev_code();
    return check_result("test_core");
}

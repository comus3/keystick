/* fw: the Keychron HE analog-matrix protocol (raw HID, command group A9), K10 HE.
 *
 * Source: github.com/Keychron/qmk_firmware branch 2025q3, keyboards/keychron/common/analog_matrix/
 * (analog_matrix.c analog_matrix_rx, profile.c, action_joystick.c, game_controller_common.h).
 *
 * A key in "gamepad" advance mode stops being a key: its travel drives one direction of a HID
 * joystick axis the board itself reports (6 signed axes, -127..127), with no polling from the PC.
 * AMC_SET_ADVANCE_MODE changes the profile in the board's RAM only (nothing is saved until
 * AMC_SAVE_PROFILE, which this module cannot build and ks_fw_allowed refuses), so a replug
 * restores the stored profile. Pure. */
#ifndef KS_FW_H
#define KS_FW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KS_REPORT_LEN 32

enum {
    KS_AMC_GET_VERSION = 0x01,
    KS_AMC_GET_PROFILES_INFO = 0x10,
    KS_AMC_GET_PROFILE_RAW = 0x12,
    KS_AMC_SET_ADVANCE_MODE = 0x15,
    KS_AMC_GET_CURVE = 0x20,
    KS_AMC_GET_GAME_CONTROLLER_MODE = 0x22,
};

enum { KS_ADV_CLEAR = 0, KS_ADV_GAME_CONTROLLER = 2 }; /* profile.c ADV_MODE_* */
enum { KS_AKM_GAMEPAD = 4 };                           /* adv_mode nibble of a key config */
enum { KS_GC_MASK_XINPUT = 1, KS_GC_MASK_TYPING = 2 };

/* Firmware axis slots (game_controller_common.h GC_*): slot 2i = negative, 2i+1 = positive side
 * of axis i (X, Y, Z, RX, RY, RZ). The firmware inverts Y and RY on output, so "up" slots read
 * negative. */
enum ks_slot {
    KS_SLOT_X_NEG = 0,
    KS_SLOT_X_POS = 1,
    KS_SLOT_Y_POS = 2,
    KS_SLOT_Y_NEG = 3,
    KS_SLOT_Z_NEG = 4,
    KS_SLOT_Z_POS = 5,
    KS_SLOT_RX_NEG = 6,
    KS_SLOT_RX_POS = 7,
    KS_SLOT_RY_POS = 8,
    KS_SLOT_RY_NEG = 9,
    KS_SLOT_RZ_NEG = 10,
    KS_SLOT_RZ_POS = 11,
    KS_GC_MAX = 12,
};

/* The board's keys (src/keymap.c, generated): lower-case name, matrix position. */
struct ks_keypos {
    const char *name;
    uint8_t row;
    uint8_t col;
};
extern const struct ks_keypos ks_keymap[];
extern const size_t ks_keymap_len;
extern const unsigned ks_matrix_rows;
extern const unsigned ks_matrix_cols;
#define KS_MAX_KEYS 128

/* Index in ks_keymap of a key name (any case), or -1. */
int ks_key_index(const char *name);

/* The only commands this tool may send: reads, and the RAM-only per-key mode change. */
bool ks_fw_allowed(const uint8_t *payload, size_t len);

/* Requests: fill a zero-padded report. */
void ks_fw_get_profiles_info(uint8_t out[KS_REPORT_LEN]);
void ks_fw_get_mode(uint8_t out[KS_REPORT_LEN]);
void ks_fw_get_curve(uint8_t out[KS_REPORT_LEN]);
void ks_fw_get_key_config(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col);
/* false (nothing built) for a slot that is not an axis half. */
bool ks_fw_set_gamepad(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col,
                       unsigned slot);
void ks_fw_clear(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col);

/* Replies. */
struct ks_profiles_info {
    unsigned current;
    unsigned count;
    unsigned size;
};
struct ks_fw_mode {
    bool xinput;
    bool typing;
};
struct ks_curve {
    uint8_t point[4][2];
};
struct ks_key_config {
    unsigned adv_mode; /* 0 = plain key, 4 = gamepad */
    unsigned data;     /* axis slot / button */
};

struct ks_profiles_info ks_fw_parse_profiles_info(const uint8_t r[KS_REPORT_LEN]);
struct ks_fw_mode ks_fw_parse_mode(const uint8_t r[KS_REPORT_LEN]);
struct ks_curve ks_fw_parse_curve(const uint8_t r[KS_REPORT_LEN]);
struct ks_key_config ks_fw_parse_key_config(const uint8_t r[KS_REPORT_LEN]);
bool ks_fw_ok(const uint8_t r[KS_REPORT_LEN]);

#endif

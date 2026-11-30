#include "fw.h"

#include <string.h>
#include <strings.h>

int ks_key_index(const char *name)
{
    for (size_t i = 0; i < ks_keymap_len; i++) {
        if (strcasecmp(ks_keymap[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool ks_fw_allowed(const uint8_t *payload, size_t len)
{
    static const uint8_t allowed[] = {
        KS_AMC_GET_VERSION, KS_AMC_GET_PROFILES_INFO,        KS_AMC_GET_PROFILE_RAW,
        KS_AMC_SET_ADVANCE_MODE, KS_AMC_GET_CURVE, KS_AMC_GET_GAME_CONTROLLER_MODE,
    };
    if (len < 2 || payload[0] != 0xA9) {
        return false;
    }
    for (size_t i = 0; i < sizeof allowed; i++) {
        if (payload[1] == allowed[i]) {
            return true;
        }
    }
    return false;
}

static void start(uint8_t out[KS_REPORT_LEN], uint8_t cmd)
{
    memset(out, 0, KS_REPORT_LEN);
    out[0] = 0xA9;
    out[1] = cmd;
}

void ks_fw_get_profiles_info(uint8_t out[KS_REPORT_LEN])
{
    start(out, KS_AMC_GET_PROFILES_INFO);
}

void ks_fw_get_mode(uint8_t out[KS_REPORT_LEN])
{
    start(out, KS_AMC_GET_GAME_CONTROLLER_MODE);
}

void ks_fw_get_curve(uint8_t out[KS_REPORT_LEN])
{
    start(out, KS_AMC_GET_CURVE);
}

void ks_fw_get_key_config(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col)
{
    unsigned off = 4 + 4 * (row * ks_matrix_cols + col); /* the 4-byte global config comes first */
    start(out, KS_AMC_GET_PROFILE_RAW);
    out[2] = (uint8_t)profile;
    out[3] = (uint8_t)(off & 0xFF);
    out[4] = (uint8_t)(off >> 8);
    out[5] = 4;
}

bool ks_fw_set_gamepad(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col,
                       unsigned slot)
{
    if (slot >= KS_GC_MAX) {
        return false;
    }
    start(out, KS_AMC_SET_ADVANCE_MODE);
    out[2] = (uint8_t)profile;
    out[3] = KS_ADV_GAME_CONTROLLER;
    out[4] = (uint8_t)row;
    out[5] = (uint8_t)col;
    out[6] = (uint8_t)slot;
    return true;
}

void ks_fw_clear(uint8_t out[KS_REPORT_LEN], unsigned profile, unsigned row, unsigned col)
{
    start(out, KS_AMC_SET_ADVANCE_MODE);
    out[2] = (uint8_t)profile;
    out[3] = KS_ADV_CLEAR;
    out[4] = (uint8_t)row;
    out[5] = (uint8_t)col;
    out[6] = 0;
}

struct ks_profiles_info ks_fw_parse_profiles_info(const uint8_t r[KS_REPORT_LEN])
{
    struct ks_profiles_info p = {r[2], r[3], (unsigned)r[4] | ((unsigned)r[5] << 8)};
    return p;
}

struct ks_fw_mode ks_fw_parse_mode(const uint8_t r[KS_REPORT_LEN])
{
    struct ks_fw_mode m = {(r[3] & KS_GC_MASK_XINPUT) != 0, (r[3] & KS_GC_MASK_TYPING) != 0};
    return m;
}

struct ks_curve ks_fw_parse_curve(const uint8_t r[KS_REPORT_LEN])
{
    struct ks_curve c;
    for (size_t i = 0; i < 4; i++) {
        c.point[i][0] = r[2 + 2 * i];
        c.point[i][1] = r[3 + 2 * i];
    }
    return c;
}

struct ks_key_config ks_fw_parse_key_config(const uint8_t r[KS_REPORT_LEN])
{
    struct ks_key_config k = {(unsigned)r[8] >> 4, r[9]};
    return k;
}

bool ks_fw_ok(const uint8_t r[KS_REPORT_LEN])
{
    return r[2] == 0;
}

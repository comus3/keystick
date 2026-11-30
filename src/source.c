#include "source.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "hidlink.h"

/* evdev key code -> the board's key name (as in presets). Firmware-only keys (fn, rgb, cortana)
 * send no key code. */
static const struct {
    unsigned code;
    const char *name;
} key_table[] = {
    {KEY_ESC, "esc"}, {KEY_F1, "f1"}, {KEY_F2, "f2"}, {KEY_F3, "f3"}, {KEY_F4, "f4"}, {KEY_F5, "f5"},
    {KEY_F6, "f6"}, {KEY_F7, "f7"}, {KEY_F8, "f8"}, {KEY_F9, "f9"}, {KEY_F10, "f10"}, {KEY_F11, "f11"},
    {KEY_F12, "f12"}, {KEY_SYSRQ, "printscreen"}, {KEY_GRAVE, "grave"}, {KEY_1, "1"}, {KEY_2, "2"},
    {KEY_3, "3"}, {KEY_4, "4"}, {KEY_5, "5"}, {KEY_6, "6"}, {KEY_7, "7"}, {KEY_8, "8"}, {KEY_9, "9"},
    {KEY_0, "0"}, {KEY_MINUS, "minus"}, {KEY_EQUAL, "equal"}, {KEY_BACKSPACE, "backspace"},
    {KEY_INSERT, "insert"}, {KEY_HOME, "home"}, {KEY_PAGEUP, "pageup"}, {KEY_NUMLOCK, "numlock"},
    {KEY_KPSLASH, "kpslash"}, {KEY_KPASTERISK, "kpstar"}, {KEY_KPMINUS, "kpminus"}, {KEY_TAB, "tab"},
    {KEY_Q, "q"}, {KEY_W, "w"}, {KEY_E, "e"}, {KEY_R, "r"}, {KEY_T, "t"}, {KEY_Y, "y"}, {KEY_U, "u"},
    {KEY_I, "i"}, {KEY_O, "o"}, {KEY_P, "p"}, {KEY_LEFTBRACE, "lbracket"}, {KEY_RIGHTBRACE, "rbracket"},
    {KEY_BACKSLASH, "backslash"}, {KEY_DELETE, "delete"}, {KEY_END, "end"}, {KEY_PAGEDOWN, "pagedown"},
    {KEY_KP7, "kp7"}, {KEY_KP8, "kp8"}, {KEY_KP9, "kp9"}, {KEY_KPPLUS, "kpplus"}, {KEY_CAPSLOCK, "caps"},
    {KEY_A, "a"}, {KEY_S, "s"}, {KEY_D, "d"}, {KEY_F, "f"}, {KEY_G, "g"}, {KEY_H, "h"}, {KEY_J, "j"},
    {KEY_K, "k"}, {KEY_L, "l"}, {KEY_SEMICOLON, "semicolon"}, {KEY_APOSTROPHE, "quote"},
    {KEY_ENTER, "enter"}, {KEY_KP4, "kp4"}, {KEY_KP5, "kp5"}, {KEY_KP6, "kp6"},
    {KEY_LEFTSHIFT, "lshift"}, {KEY_Z, "z"}, {KEY_X, "x"}, {KEY_C, "c"}, {KEY_V, "v"}, {KEY_B, "b"},
    {KEY_N, "n"}, {KEY_M, "m"}, {KEY_COMMA, "comma"}, {KEY_DOT, "dot"}, {KEY_SLASH, "slash"},
    {KEY_RIGHTSHIFT, "rshift"}, {KEY_UP, "up"}, {KEY_KP1, "kp1"}, {KEY_KP2, "kp2"}, {KEY_KP3, "kp3"},
    {KEY_KPENTER, "kpenter"}, {KEY_LEFTCTRL, "lctrl"}, {KEY_LEFTMETA, "lgui"}, {KEY_LEFTALT, "lalt"},
    {KEY_SPACE, "space"}, {KEY_RIGHTALT, "ralt"}, {KEY_RIGHTMETA, "rgui"}, {KEY_RIGHTCTRL, "rctrl"},
    {KEY_LEFT, "left"}, {KEY_DOWN, "down"}, {KEY_RIGHT, "right"}, {KEY_KP0, "kp0"}, {KEY_KPDOT, "kpdot"},
};

int ks_key_from_evdev(unsigned code)
{
    for (size_t i = 0; i < sizeof key_table / sizeof key_table[0]; i++) {
        if (key_table[i].code == code) {
            return ks_key_index(key_table[i].name);
        }
    }
    return -1;
}

int ks_axis_from_evdev(unsigned code)
{
    switch (code) {
    case ABS_X:
        return KS_AX_X;
    case ABS_Y:
        return KS_AX_Y;
    case ABS_Z:
        return KS_AX_Z;
    case ABS_RX:
        return KS_AX_RX;
    case ABS_RY:
        return KS_AX_RY;
    case ABS_RZ:
        return KS_AX_RZ;
    default:
        return -1;
    }
}

#define BITS_LEN(max) (((max) / 8) + 1)

static bool has_bit(const unsigned char *bits, unsigned bit)
{
    return (((unsigned)bits[bit / 8] >> (bit % 8)) & 1U) != 0;
}

static int only_event(const struct dirent *e)
{
    return strncmp(e->d_name, "event", 5) == 0;
}

/* What a node is, for one board: 1 = its joystick, 2 = its keyboard, 0 = neither. */
static int classify(int fd, const struct ks_usb_id *board)
{
    struct input_id id;
    unsigned char ev[BITS_LEN(EV_MAX)] = {0};
    unsigned char keys[BITS_LEN(KEY_MAX)] = {0};
    if (ioctl(fd, EVIOCGID, &id) != 0 || id.vendor != board->vendor || id.product != board->product) {
        return 0;
    }
    if (ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) < 0 || ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0) {
        return 0;
    }
    if (has_bit(ev, EV_ABS) && has_bit(keys, BTN_JOYSTICK)) {
        return 1;
    }
    if (has_bit(keys, KEY_A) && has_bit(keys, KEY_ENTER)) {
        return 2;
    }
    return 0;
}

static void find_one(const struct ks_usb_id *board, struct ks_devs *out)
{
    struct dirent **names = NULL;
    int n = scandir("/dev/input", &names, only_event, alphasort);
    for (int i = 0; i < n; i++) {
        char path[64];
        int w = snprintf(path, sizeof path, "/dev/input/%.40s", names[i]->d_name);
        int fd = w > 0 && (size_t)w < sizeof path ? open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
        if (fd >= 0) {
            int kind = classify(fd, board);
            if (kind == 1 && out->joy_fd < 0) {
                out->joy_fd = fd;
                memcpy(out->joy_path, path, sizeof path);
            } else if (kind == 2 && out->kbd_fd < 0) {
                out->kbd_fd = fd;
                memcpy(out->kbd_path, path, sizeof path);
            } else {
                (void)close(fd);
            }
        }
        free(names[i]);
    }
    free(names);
}

bool ks_source_find(const struct ks_usb_id *boards, size_t count, struct ks_devs *out)
{
    static const struct ks_usb_id known[] = {{KS_VID, KS_PID_CABLE}, {KS_VID, KS_PID_DONGLE}};
    if (boards == NULL) {
        boards = known;
        count = sizeof known / sizeof known[0];
    }
    for (size_t b = 0; b < count; b++) {
        memset(out, 0, sizeof *out);
        out->joy_fd = out->kbd_fd = -1;
        find_one(&boards[b], out);
        if (out->joy_fd >= 0) {
            return true;
        }
        ks_source_close(out);
    }
    return false;
}

void ks_source_close(struct ks_devs *devs)
{
    if (devs->joy_fd >= 0) {
        (void)close(devs->joy_fd);
    }
    if (devs->kbd_fd >= 0) {
        (void)close(devs->kbd_fd);
    }
    devs->joy_fd = devs->kbd_fd = -1;
}

int ks_source_read(int fd, bool joystick, struct ks_input *out, int max)
{
    struct input_event ev[32];
    int count = 0;
    while (count < max) {
        ssize_t n = read(fd, ev, sizeof ev);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno == EAGAIN ? count : -1;
        }
        if (n == 0) {
            return -1;
        }
        size_t got = (size_t)n / sizeof ev[0];
        for (size_t i = 0; i < got && count < max; i++) {
            int index = -1;
            if (joystick && ev[i].type == EV_ABS) {
                index = ks_axis_from_evdev(ev[i].code);
                out[count].kind = KS_IN_AXIS;
            } else if (!joystick && ev[i].type == EV_KEY && (ev[i].value == 0 || ev[i].value == 1)) {
                index = ks_key_from_evdev(ev[i].code);
                out[count].kind = KS_IN_KEY;
            }
            if (index >= 0) {
                out[count].index = index;
                out[count].value = ev[i].value;
                count++;
            }
        }
        if (got < sizeof ev / sizeof ev[0]) {
            break;
        }
    }
    return count;
}

/* End to end over real uinput devices: a pretend board joystick in, the virtual controller out.
 *
 * Creates input devices on the machine for a second, so it only runs with KEYSTICK_UINPUT=1. */
#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "daemon.h"
#include "fake.h"

/* pid.codes test id: never a real board */
static const struct ks_usb_id FAKE_ID = {0x1209, 0x7E57};
static struct fake_board board;

static void nap(long ms)
{
    struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
    (void)nanosleep(&t, NULL);
}

static int make_fake_board(void)
{
    static const unsigned axes[] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ};
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    bool ok = ioctl(fd, UI_SET_EVBIT, EV_KEY) == 0 && ioctl(fd, UI_SET_EVBIT, EV_ABS) == 0 &&
              ioctl(fd, UI_SET_KEYBIT, BTN_JOYSTICK) == 0;
    for (size_t i = 0; ok && i < 6; i++) {
        struct uinput_abs_setup a;
        memset(&a, 0, sizeof a);
        a.code = (unsigned short)axes[i];
        a.absinfo.minimum = -127;
        a.absinfo.maximum = 127;
        a.absinfo.flat = 15;
        ok = ioctl(fd, UI_SET_ABSBIT, axes[i]) == 0 && ioctl(fd, UI_ABS_SETUP, &a) == 0;
    }
    struct uinput_setup s;
    memset(&s, 0, sizeof s);
    s.id.bustype = BUS_USB;
    s.id.vendor = (unsigned short)FAKE_ID.vendor;
    s.id.product = (unsigned short)FAKE_ID.product;
    (void)snprintf(s.name, sizeof s.name, "keystick test board");
    ok = ok && ioctl(fd, UI_DEV_SETUP, &s) == 0 && ioctl(fd, UI_DEV_CREATE) == 0;
    if (!ok) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

static void emit(int fd, unsigned type, unsigned code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    CHECK(write(fd, &ev, sizeof ev) == (ssize_t)sizeof ev);
}

/* The node of the controller the daemon made, checked for what games look at. */
static int open_virtual_pad(void)
{
    int found = -1;
    int count = 0;
    for (int i = 0; i < 64; i++) {
        char path[32];
        char name[128] = "";
        char phys[64] = "";
        struct input_id id;
        (void)snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) >= 0 && ioctl(fd, EVIOCGPHYS(sizeof phys - 1), phys) >= 0 &&
            ioctl(fd, EVIOCGID, &id) == 0 && strcmp(name, KS_PAD_NAME) == 0 && strcmp(phys, KS_PAD_PHYS) == 0) {
            count++;
            CHECK(id.vendor == 0x045E && id.product == 0x028E);
            unsigned char keys[KEY_MAX / 8 + 1] = {0};
            unsigned char abs[ABS_MAX / 8 + 1] = {0};
            CHECK(ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0);
            CHECK(ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) >= 0);
            CHECK((keys[BTN_SOUTH / 8] >> (BTN_SOUTH % 8) & 1) != 0);
            CHECK((abs[ABS_RZ / 8] >> (ABS_RZ % 8) & 1) != 0 && (abs[ABS_HAT0Y / 8] >> (ABS_HAT0Y % 8) & 1) != 0);
            if (found < 0) {
                found = fd;
                continue;
            }
        }
        (void)close(fd);
    }
    CHECK(count == 1);
    return found;
}

static struct ks_link *w_link_open(void *ctx)
{
    (void)ctx;
    return fake_open(&board);
}

static bool w_find(void *ctx, struct ks_devs *out)
{
    (void)ctx;
    return ks_source_find(&FAKE_ID, 1, out);
}

static void w_close_devs(void *ctx, struct ks_devs *devs)
{
    (void)ctx;
    ks_source_close(devs);
}

static bool w_joy_present(void *ctx, const struct ks_devs *devs)
{
    (void)ctx;
    return access(devs->joy_path, F_OK) == 0;
}

static struct ks_pad *w_pad_open(void *ctx, char *err, size_t errlen)
{
    (void)ctx;
    return ks_pad_open(err, errlen);
}

static double w_mono(void *ctx)
{
    struct timespec t;
    (void)ctx;
    (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static double w_wall(void *ctx)
{
    (void)ctx;
    return (double)time(NULL);
}

static void w_sleep(void *ctx, double seconds)
{
    (void)ctx;
    nap((long)(seconds * 1000));
}

static void test_fake_board_to_virtual_pad(void)
{
    char dir[] = "/tmp/keystick-test-XXXXXX";
    char path[PATH_MAX + 32];
    static struct ks_config cfg;
    static struct ks_daemon d;
    CHECK(mkdtemp(dir) != NULL);
    (void)snprintf(cfg.presets_dir, sizeof cfg.presets_dir, "%s/presets", dir);
    (void)snprintf(cfg.state_dir, sizeof cfg.state_dir, "%s/st", dir);
    CHECK(mkdir(cfg.presets_dir, 0700) == 0);
    (void)snprintf(path, sizeof path, "%s/drive.toml", cfg.presets_dir);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (f != NULL) {
        (void)fputs("[analog]\na = \"lx-\"\nd = \"lx+\"\nw = \"rt\"\ns = \"lt\"\n"
                    "[buttons]\na = \"enter\"\n[shape]\ndeadzone = 0.0\nfull_at = 1.0\n",
                    f);
        (void)fclose(f);
    }
    int fake = make_fake_board();
    CHECK(fake >= 0);
    if (fake < 0) {
        return;
    }
    const struct ks_world w = {NULL, w_link_open, w_find, w_close_devs, w_joy_present, w_pad_open,
                               w_mono, w_wall, w_sleep, NULL};
    ks_daemon_init(&d, &w, &cfg);
    nap(500); /* udev settles the new node */
    char reply[KS_REPLY_LEN];
    ks_daemon_on(&d, "drive", NULL, reply);
    CHECK(strcmp(reply, "ok") == 0);
    if (strcmp(reply, "ok") != 0) {
        (void)fprintf(stderr, "%s\n", reply);
    }
    nap(500);
    int vp = open_virtual_pad();
    CHECK(vp >= 0);
    CHECK(fake_analog_count(&board, 0) == 4);

    emit(fake, EV_ABS, ABS_X, -127); /* A fully down */
    emit(fake, EV_ABS, ABS_Z, 64);   /* W half way */
    emit(fake, EV_ABS, ABS_RZ, 127); /* S fully down */
    emit(fake, EV_SYN, SYN_REPORT, 0);
    for (int i = 0; i < 20 && d.on; i++) {
        struct pollfd p = {d.devs.joy_fd, POLLIN, 0};
        if (poll(&p, 1, 50) > 0) {
            struct ks_input in[64];
            int n = ks_source_read(d.devs.joy_fd, true, in, 64);
            CHECK(n >= 0);
            for (int k = 0; k < n; k++) {
                ks_daemon_input(&d, &in[k]);
            }
        }
        ks_daemon_tick(&d);
    }
    int x = 0;
    int z = -1;
    int rz = -1;
    if (vp >= 0) {
        struct input_event ev[64];
        ssize_t n;
        nap(100);
        while ((n = read(vp, ev, sizeof ev)) > 0) {
            for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++) {
                if (ev[i].type == EV_ABS && ev[i].code == ABS_X) {
                    x = ev[i].value;
                } else if (ev[i].type == EV_ABS && ev[i].code == ABS_Z) {
                    z = ev[i].value;
                } else if (ev[i].type == EV_ABS && ev[i].code == ABS_RZ) {
                    rz = ev[i].value;
                }
            }
        }
        (void)close(vp);
    }
    CHECK(x == -32767);
    CHECK(rz == 129); /* throttle = right trigger: round(64 / 127 * 255) */
    CHECK(z == 255);  /* brake = left trigger */
    ks_daemon_shutdown(&d);
    (void)ioctl(fake, UI_DEV_DESTROY);
    (void)close(fake);
    CHECK(fake_analog_count(&board, 0) == 0 && board.open_links == 0);
    (void)unlink(path);
    (void)rmdir(cfg.presets_dir);
    (void)snprintf(path, sizeof path, "%s/st/applied.json", dir);
    (void)unlink(path);
    (void)rmdir(cfg.state_dir);
    (void)rmdir(dir);
}

int main(void)
{
    const char *want = getenv("KEYSTICK_UINPUT");
    if (want == NULL || strcmp(want, "1") != 0) {
        printf("test_uinput: skipped (set KEYSTICK_UINPUT=1)\n");
        return 0;
    }
    test_fake_board_to_virtual_pad();
    return check_result("test_uinput");
}

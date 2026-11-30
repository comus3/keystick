/* keystick: analog keys of the Keychron K10 HE as a virtual controller.
 *
 *   keystick run                 the daemon (idle, with nothing open, until a preset is on)
 *   keystick on PRESET | off     switch a preset on by hand / back to a normal keyboard
 *   keystick gate on|off|auto    open or close the analog gate by hand (auto = follow the preset)
 *   keystick status
 *   keystick doctor              read-only check of board, uinput and presets
 *   keystick monitor [--seconds N]   live bars of the virtual controller
 */
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "daemon.h"
#include "hidlink.h"
#include "pad.h"
#include "source.h"

#define EVENT_RETRY 5.0 /* seconds between attempts to reach the event socket */

/* -- the real world ------------------------------------------------------------------------ */

static double now_of(clockid_t clock)
{
    struct timespec t;
    (void)clock_gettime(clock, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static bool real_find(void *ctx, struct ks_devs *out)
{
    (void)ctx;
    return ks_source_find(NULL, 0, out);
}

static void real_close_devs(void *ctx, struct ks_devs *devs)
{
    (void)ctx;
    ks_source_close(devs);
}

static bool real_joy_present(void *ctx, const struct ks_devs *devs)
{
    (void)ctx;
    return devs->joy_fd >= 0 && access(devs->joy_path, F_OK) == 0;
}

static struct ks_pad *real_pad_open(void *ctx, char *err, size_t errlen)
{
    (void)ctx;
    return ks_pad_open(err, errlen);
}

static double real_mono(void *ctx)
{
    (void)ctx;
    return now_of(CLOCK_MONOTONIC);
}

static double real_wall(void *ctx)
{
    (void)ctx;
    return now_of(CLOCK_REALTIME);
}

static void real_sleep(void *ctx, double seconds)
{
    (void)ctx;
    struct timespec t = {(time_t)seconds, (long)((seconds - (double)(time_t)seconds) * 1e9)};
    (void)nanosleep(&t, NULL);
}

static void real_log(void *ctx, const char *line)
{
    (void)ctx;
    (void)fprintf(stderr, "keystick: %s\n", line);
}

static const struct ks_world real_world = {
    .ctx = NULL,
    .link_open = ks_hid_open,
    .find = real_find,
    .close_devs = real_close_devs,
    .joy_present = real_joy_present,
    .pad_open = real_pad_open,
    .mono = real_mono,
    .wall = real_wall,
    .sleep = real_sleep,
    .log = real_log,
};

/* -- control socket ------------------------------------------------------------------------ */

static bool socket_address(struct sockaddr_un *addr)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    memset(addr, 0, sizeof *addr);
    addr->sun_family = AF_UNIX;
    if (runtime == NULL || runtime[0] != '/') {
        return false;
    }
    int w = snprintf(addr->sun_path, sizeof addr->sun_path, "%s/keystick.sock", runtime);
    return w > 0 && (size_t)w < sizeof addr->sun_path;
}

/* One request to the running daemon. The reply (to be freed) or NULL with errno set. */
static char *send_line(const char *line, int timeout_s)
{
    struct sockaddr_un addr;
    if (!socket_address(&addr)) {
        errno = ENOENT;
        return NULL;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return NULL;
    }
    struct timeval tv = {timeout_s, 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char out[300];
    int n = snprintf(out, sizeof out, "%s\n", line);
    char *reply = NULL;
    size_t len = 0;
    if (n > 0 && (size_t)n < sizeof out && connect(fd, (const struct sockaddr *)&addr, sizeof addr) == 0 &&
        write(fd, out, (size_t)n) == n) {
        for (;;) {
            char chunk[4096];
            ssize_t got = read(fd, chunk, sizeof chunk);
            if (got <= 0) {
                break;
            }
            char *bigger = realloc(reply, len + (size_t)got + 1);
            if (bigger == NULL) {
                break;
            }
            reply = bigger;
            memcpy(reply + len, chunk, (size_t)got);
            len += (size_t)got;
            reply[len] = '\0';
            if (reply[len - 1] == '\n') {
                break;
            }
        }
    }
    int saved = errno;
    (void)close(fd);
    while (len > 0 && (reply[len - 1] == '\n' || reply[len - 1] == '\r')) {
        reply[--len] = '\0';
    }
    if (reply == NULL) {
        errno = saved != 0 ? saved : EIO;
    }
    return reply;
}

static int listen_socket(void)
{
    struct sockaddr_un addr;
    if (!socket_address(&addr)) {
        (void)fprintf(stderr, "keystick: XDG_RUNTIME_DIR is not set\n");
        return -1;
    }
    char *alive = send_line("status", 1);
    if (alive != NULL) {
        free(alive);
        (void)fprintf(stderr, "keystick already runs\n");
        return -1;
    }
    (void)unlink(addr.sun_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        return -1;
    }
    mode_t old = umask(077);
    int bound = bind(fd, (const struct sockaddr *)&addr, sizeof addr);
    (void)umask(old);
    if (bound != 0 || listen(fd, 4) != 0) {
        (void)fprintf(stderr, "keystick: %s: %s\n", addr.sun_path, strerror(errno));
        (void)close(fd);
        return -1;
    }
    return fd;
}

/* One client: a line in, a line out. A client that says nothing is dropped after two seconds. */
static void serve_client(struct ks_daemon *d, int srv)
{
    int conn = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
    if (conn < 0) {
        return;
    }
    struct timeval tv = {2, 0};
    (void)setsockopt(conn, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    (void)setsockopt(conn, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char line[512];
    ssize_t n = read(conn, line, sizeof line - 1);
    if (n > 0) {
        line[n] = '\0';
        line[strcspn(line, "\n")] = '\0';
        char *reply = ks_daemon_handle(d, line);
        if (reply != NULL) {
            size_t len = strlen(reply);
            if (write(conn, reply, len) == (ssize_t)len) {
                (void)!write(conn, "\n", 1);
            }
            free(reply);
        }
    }
    (void)close(conn);
}

/* -- event socket: presets that follow games ------------------------------------------------
 * Optional ($KEYSTICK_EVENT_SOCKET): a line-based publish/subscribe socket. After the greeting
 * below, the peer sends "game.start {"key": "..."}" and "game.quit {"key": "..."}" lines. */

struct event_bus {
    const char *path; /* NULL = not configured */
    int fd;
    double retry_at;
    char buf[4096];
    size_t len;
};

static void bus_connect(struct event_bus *bus)
{
    static const char hello[] = "hello keystick 1\nsub game.start\nsub game.quit\n";
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    bus->retry_at = now_of(CLOCK_MONOTONIC) + EVENT_RETRY;
    bus->len = 0;
    int w = snprintf(addr.sun_path, sizeof addr.sun_path, "%s", bus->path);
    if (w <= 0 || (size_t)w >= sizeof addr.sun_path) {
        return;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return;
    }
    if (connect(fd, (const struct sockaddr *)&addr, sizeof addr) != 0 ||
        write(fd, hello, sizeof hello - 1) != (ssize_t)(sizeof hello - 1) ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        (void)close(fd);
        return;
    }
    bus->fd = fd;
}

static void bus_line(struct ks_daemon *d, char *line)
{
    char *payload = strchr(line, ' ');
    if (payload == NULL) {
        return;
    }
    *payload++ = '\0';
    if (strcmp(line, "game.start") != 0 && strcmp(line, "game.quit") != 0) {
        return;
    }
    json_t *root = json_loads(payload, 0, NULL);
    const char *key = json_string_value(json_object_get(root, "key"));
    if (key != NULL) {
        ks_daemon_game_event(d, line, key);
    }
    json_decref(root);
}

static void bus_read(struct ks_daemon *d, struct event_bus *bus)
{
    ssize_t n = read(bus->fd, bus->buf + bus->len, sizeof bus->buf - 1 - bus->len);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
        return;
    }
    if (n <= 0) {
        (void)close(bus->fd);
        bus->fd = -1;
        bus->retry_at = now_of(CLOCK_MONOTONIC) + EVENT_RETRY;
        return;
    }
    bus->len += (size_t)n;
    bus->buf[bus->len] = '\0';
    char *start = bus->buf;
    char *nl;
    while ((nl = strchr(start, '\n')) != NULL) {
        *nl = '\0';
        bus_line(d, start);
        start = nl + 1;
    }
    bus->len = strlen(start);
    memmove(bus->buf, start, bus->len + 1);
    if (bus->len >= sizeof bus->buf - 1) {
        bus->len = 0; /* a line that long is not ours */
    }
}

/* -- run ----------------------------------------------------------------------------------- */

static bool drain(struct ks_daemon *d, int fd, bool joystick)
{
    struct ks_input in[64];
    int n = ks_source_read(fd, joystick, in, 64);
    for (int i = 0; i < n; i++) {
        ks_daemon_input(d, &in[i]);
    }
    return n >= 0;
}

static int cmd_run(void)
{
    struct ks_config cfg;
    char err[400] = "";
    if (!ks_config_load(NULL, &cfg, err, sizeof err)) {
        (void)fprintf(stderr, "keystick: configuration ignored: %s\n", err);
    }
    sigset_t mask;
    (void)sigemptyset(&mask);
    (void)sigaddset(&mask, SIGTERM);
    (void)sigaddset(&mask, SIGINT);
    (void)sigprocmask(SIG_BLOCK, &mask, NULL);
    (void)signal(SIGPIPE, SIG_IGN);
    int sig = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    int srv = listen_socket();
    if (sig < 0 || srv < 0) {
        if (sig >= 0) {
            (void)close(sig);
        }
        if (srv >= 0) {
            (void)close(srv);
        }
        ks_config_free(&cfg);
        return 1;
    }
    static struct ks_daemon d; /* large: not on the stack */
    ks_daemon_init(&d, &real_world, &cfg);
    ks_daemon_recover(&d);
    struct event_bus bus = {getenv("KEYSTICK_EVENT_SOCKET"), -1, 0.0, "", 0};
    if (bus.path != NULL && bus.path[0] == '\0') {
        bus.path = NULL;
    }
    (void)fprintf(stderr, "keystick: ready\n");
    bool stop = false;
    while (!stop) {
        if (bus.path != NULL && bus.fd < 0 && now_of(CLOCK_MONOTONIC) >= bus.retry_at) {
            bus_connect(&bus);
        }
        struct pollfd fds[5] = {
            {sig, POLLIN, 0}, {srv, POLLIN, 0}, {bus.fd, POLLIN, 0},
            {d.on && !d.waiting ? d.devs.joy_fd : -1, POLLIN, 0},
            {d.on && !d.waiting ? d.devs.kbd_fd : -1, POLLIN, 0},
        };
        int timeout = d.on ? KS_TICK_MS : bus.path != NULL && bus.fd < 0 ? (int)(EVENT_RETRY * 1000) : -1;
        if (poll(fds, 5, timeout) < 0 && errno != EINTR) {
            break;
        }
        if ((fds[0].revents & POLLIN) != 0) {
            stop = true;
        }
        if ((fds[1].revents & POLLIN) != 0) {
            serve_client(&d, srv);
        }
        if (fds[2].revents != 0 && bus.fd >= 0) {
            bus_read(&d, &bus);
        }
        /* a command above may have closed or replaced the nodes: only read what is still ours */
        bool lost = false;
        if (fds[3].revents != 0 && d.on && !d.waiting && fds[3].fd == d.devs.joy_fd) {
            lost = !drain(&d, d.devs.joy_fd, true) || lost;
        }
        if (fds[4].revents != 0 && d.on && !d.waiting && fds[4].fd == d.devs.kbd_fd) {
            lost = !drain(&d, d.devs.kbd_fd, false) || lost;
        }
        if (lost) {
            ks_daemon_lost(&d);
        }
        ks_daemon_tick(&d);
    }
    ks_daemon_shutdown(&d);
    struct sockaddr_un addr;
    if (socket_address(&addr)) {
        (void)unlink(addr.sun_path);
    }
    if (bus.fd >= 0) {
        (void)close(bus.fd);
    }
    (void)close(srv);
    (void)close(sig);
    ks_config_free(&cfg);
    return 0;
}

/* -- client commands ----------------------------------------------------------------------- */

static char *ask(const char *line)
{
    char *reply = send_line(line, 5);
    if (reply == NULL) {
        if (errno == ENOENT || errno == ECONNREFUSED) {
            (void)printf("keystick is not running (systemctl --user start keystick)\n");
        } else {
            (void)printf("keystick is not answering: %s\n", strerror(errno));
        }
    }
    return reply;
}

static int cmd_simple(const char *line)
{
    char *reply = ask(line);
    if (reply == NULL) {
        return 1;
    }
    (void)printf("%s\n", reply);
    int rc = strncmp(reply, "error", 5) == 0 ? 1 : 0;
    free(reply);
    return rc;
}

static void print_list(const char *label, const json_t *array, const char *sep)
{
    (void)printf("%s", label);
    size_t n = json_array_size(array);
    for (size_t i = 0; i < n; i++) {
        (void)printf("%s%s", i > 0 ? sep : "", json_string_value(json_array_get(array, i)));
    }
    (void)printf("%s\n", n == 0 ? "none" : "");
}

static int cmd_status(void)
{
    char *reply = ask("status");
    if (reply == NULL) {
        return 1;
    }
    json_t *st = json_loads(reply, 0, NULL);
    free(reply);
    if (!json_is_object(st)) {
        json_decref(st);
        (void)printf("keystick gave an answer that is not a status\n");
        return 1;
    }
    const char *state = json_string_value(json_object_get(st, "state"));
    if (state == NULL || strcmp(state, "on") != 0) {
        (void)printf("off\n");
    } else {
        const char *game = json_string_value(json_object_get(st, "by_game"));
        (void)printf("on: preset %s, gate %s%s%s\n", json_string_value(json_object_get(st, "preset")),
                     json_is_true(json_object_get(st, "gate")) ? "open" : "closed (keys type normally)",
                     game != NULL ? ", for " : "", game != NULL ? game : "");
        print_list("analog keys: ", json_object_get(st, "analog_keys"), " ");
    }
    const char *error = json_string_value(json_object_get(st, "error"));
    if (error != NULL && error[0] != '\0') {
        (void)printf("error: %s\n", error);
    }
    print_list("presets: ", json_object_get(st, "presets"), ", ");
    const char *name;
    json_t *why;
    json_object_foreach(json_object_get(st, "broken_presets"), name, why)
    {
        (void)printf("broken preset %s: %s\n", name, json_string_value(why));
    }
    json_decref(st);
    return 0;
}

/* Read-only checks of everything the tool needs. */
static int cmd_doctor(void)
{
    bool ok = true;
    struct ks_devs devs;
    bool found = ks_source_find(NULL, 0, &devs);
    (void)printf("board joystick node: %s\n", found ? devs.joy_path : "NOT FOUND");
    (void)printf("board keyboard node: %s\n",
                 found && devs.kbd_fd >= 0 ? devs.kbd_path : "not found (buttons from keys will not work)");
    ok = ok && found;
    if (found) {
        ks_source_close(&devs);
    }
    static struct ks_board board;
    struct ks_board_info info;
    char err[KS_BOARD_ERR] = "";
    ks_board_init(&board, ks_hid_open, NULL, NULL);
    if (ks_board_info(&board, &info, err)) {
        (void)printf("board config link: ok, profile %u of %u, firmware curve", info.profiles.current + 1,
                     info.profiles.count);
        for (int i = 0; i < 4; i++) {
            (void)printf(" (%u, %u)", info.curve.point[i][0], info.curve.point[i][1]);
        }
        (void)printf("\n");
        if (info.mode.xinput) {
            (void)printf("  PROBLEM: the board is in its own XInput mode; switch it to HID joystick in "
                         "Keychron Launcher\n");
            ok = false;
        }
        if (info.mode.typing) {
            (void)printf("  note: 'typing' is on: analog keys also type their letter\n");
        }
    } else {
        (void)printf("board config link: %s\n", err);
        ok = false;
    }
    bool uinput = access("/dev/uinput", W_OK) == 0;
    (void)printf("uinput: %s\n", uinput ? "writable" : "NOT writable");
    ok = ok && uinput;
    struct ks_config cfg;
    char cerr[400] = "";
    if (!ks_config_load(NULL, &cfg, cerr, sizeof cerr)) {
        (void)printf("configuration: %s\n", cerr);
        ok = false;
    }
    struct ks_preset_set set;
    ks_preset_load_all(cfg.presets_dir, &set);
    (void)printf("presets:");
    for (size_t i = 0; i < set.good_count; i++) {
        (void)printf("%s %s", i > 0 ? "," : "", set.good[i].ident);
    }
    (void)printf("%s\n", set.good_count == 0 ? " none" : "");
    for (size_t i = 0; i < set.bad_count; i++) {
        (void)printf("  broken %s: %s\n", set.bad[i].ident, set.bad[i].error);
        ok = false;
    }
    ks_preset_set_free(&set);
    ks_config_free(&cfg);
    return ok ? 0 : 1;
}

/* -- monitor ------------------------------------------------------------------------------- */

static int open_virtual_pad(void)
{
    for (int i = 0; i < 64; i++) {
        char path[32];
        char name[128] = "";
        char phys[64] = "";
        (void)snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) >= 0 && ioctl(fd, EVIOCGPHYS(sizeof phys - 1), phys) >= 0 &&
            strcmp(name, KS_PAD_NAME) == 0 && strcmp(phys, KS_PAD_PHYS) == 0) {
            return fd;
        }
        (void)close(fd);
    }
    return -1;
}

static void bar(char *out, double v, int width, bool is_signed)
{
    int n = 0;
    if (is_signed) {
        int half = width / 2;
        int fill = (int)((v < 0 ? -v : v) * half + 0.5);
        fill = fill > half ? half : fill;
        for (int i = 0; i < half; i++) {
            out[n++] = v < 0 && i >= half - fill ? '#' : ' ';
        }
        out[n++] = '|';
        for (int i = 0; i < half; i++) {
            out[n++] = v >= 0 && i < fill ? '#' : ' ';
        }
    } else {
        int fill = (int)(v * width + 0.5);
        for (int i = 0; i < width; i++) {
            out[n++] = i < fill ? '#' : '.';
        }
    }
    out[n] = '\0';
}

static volatile sig_atomic_t interrupted;

static void on_interrupt(int signo)
{
    (void)signo;
    interrupted = 1;
}

/* Live view of the virtual controller (what games receive). */
static int cmd_monitor(double seconds)
{
    int fd = open_virtual_pad();
    if (fd < 0) {
        (void)printf("no virtual controller: switch a preset on first (keystick on <preset>)\n");
        return 1;
    }
    int x = 0;
    int z = 0;
    int rz = 0;
    double end = seconds > 0 ? now_of(CLOCK_MONOTONIC) + seconds : 0;
    (void)signal(SIGINT, on_interrupt);
    (void)printf("Ctrl+C to stop\n");
    while (interrupted == 0 && (end <= 0 || now_of(CLOCK_MONOTONIC) < end)) {
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 100) > 0) {
            struct input_event ev[32];
            ssize_t n = read(fd, ev, sizeof ev);
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                break; /* the controller is gone */
            }
            for (size_t i = 0; n > 0 && i < (size_t)n / sizeof ev[0]; i++) {
                if (ev[i].type == EV_ABS && ev[i].code == ABS_X) {
                    x = ev[i].value;
                } else if (ev[i].type == EV_ABS && ev[i].code == ABS_Z) {
                    z = ev[i].value;
                } else if (ev[i].type == EV_ABS && ev[i].code == ABS_RZ) {
                    rz = ev[i].value;
                }
            }
        }
        char steer[32];
        char brake[16];
        char throttle[16];
        double sx = (double)x / KS_PAD_STICK;
        bar(steer, sx, 24, true);
        bar(brake, (double)z / KS_PAD_TRIG, 12, false);
        bar(throttle, (double)rz / KS_PAD_TRIG, 12, false);
        (void)printf("\rsteer [%s] %+5.2f   brake [%s] %3d%%   throttle [%s] %3d%%  ", steer, sx, brake,
                     (100 * z + KS_PAD_TRIG / 2) / KS_PAD_TRIG, throttle, (100 * rz + KS_PAD_TRIG / 2) / KS_PAD_TRIG);
        (void)fflush(stdout);
    }
    (void)printf("\n");
    (void)close(fd);
    return 0;
}

static int usage(FILE *to)
{
    (void)fputs("usage: keystick run | on PRESET | off | gate on|off|auto | status | doctor | monitor [--seconds N]\n"
                "  run       the daemon (a service manager runs this)\n"
                "  on        switch a preset on\n"
                "  off       back to a normal keyboard\n"
                "  gate      open/close the analog gate by hand (auto = follow the preset)\n"
                "  status    what is on\n"
                "  doctor    read-only check of board, uinput and presets\n"
                "  monitor   live bars of the virtual controller\n",
                to);
    return to == stdout ? 0 : 2;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "";
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
        return usage(stdout);
    }
    if (strcmp(cmd, "run") == 0 && argc == 2) {
        return cmd_run();
    }
    if (strcmp(cmd, "on") == 0 && argc == 3 && strlen(argv[2]) < 64 && strpbrk(argv[2], " \t\n") == NULL) {
        char line[80];
        (void)snprintf(line, sizeof line, "on %s", argv[2]);
        return cmd_simple(line);
    }
    if (strcmp(cmd, "off") == 0 && argc == 2) {
        return cmd_simple("off");
    }
    if (strcmp(cmd, "gate") == 0 && argc == 3 &&
        (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0 || strcmp(argv[2], "auto") == 0)) {
        char line[16];
        (void)snprintf(line, sizeof line, "gate %s", argv[2]);
        return cmd_simple(line);
    }
    if (strcmp(cmd, "status") == 0 && argc == 2) {
        return cmd_status();
    }
    if (strcmp(cmd, "doctor") == 0 && argc == 2) {
        return cmd_doctor();
    }
    if (strcmp(cmd, "monitor") == 0 && (argc == 2 || (argc == 4 && strcmp(argv[2], "--seconds") == 0))) {
        return cmd_monitor(argc == 4 ? strtod(argv[3], NULL) : 0.0);
    }
    return usage(stderr);
}

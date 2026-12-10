# keystick

Analog keys of the Keychron K10 HE as a virtual Xbox controller, for Linux.

The board's hall-effect keys know how far they are pressed. keystick switches the keys you choose
to the firmware's analog (gamepad) mode, reads the joystick the board then reports by itself,
shapes the values and feeds a virtual "Microsoft X-Box 360 pad" (uinput). Steer, brake and
accelerate with A / D / S / W, as far down as you mean it.

    keystick status            what is on
    keystick on drive          switch a preset on          keystick off
    keystick monitor           live bars of what games receive (steer / brake / throttle)
    keystick gate on|off|auto  force the analog gate of a gated preset
    keystick doctor            read-only check of board, uinput, presets
    keystick run               the daemon (idle, with nothing open, until a preset is on)

One C program, no runtime besides libc and jansson. Personal tooling published as it is: patches
are welcome, there is no support promise.

## What it does to the keyboard (and what it never does)

- Firmware (Keychron/qmk_firmware 2025q3, `keyboards/keychron/common/analog_matrix`): a key in
  advance mode "gamepad" drives one half of one of 6 signed HID joystick axes (-127..127, 40 travel
  steps of 0.1 mm). The board pushes the values; nothing is polled. With the board's "typing" flag
  off (factory state, never changed here) such a key no longer types.
- The only command sent besides reads is `A9 15` (AMC_SET_ADVANCE_MODE), which changes the current
  profile in the board's RAM. Nothing is ever saved: `A9 1F` and every other writing command cannot
  be built by this program, and the function every request goes through refuses them (the tests
  try all 256 command bytes). Unplugging the board gives the stored profile back.
- Keys are given back on `off`, when the daemon stops, and from a journal
  (`~/.local/state/keystick/applied.json`) if the daemon died with keys switched.
- The config link is a raw-HID node other programs may be streaming on (a lighting daemon, the
  vendor's configurator): one request at a time, 20 ms apart, replies matched on their echo.
  A preset costs about 10 small requests.
- Cable only for switching keys (the 2.4 GHz dongle does not relay config commands).
- Throttle and brake sit on the positive halves of the board's Z and RZ axes, so they are
  independent.

## Build and install

Needs gcc, make, pkg-config, jansson and the Linux headers.

    make                      # strict build: every warning is an error (strict.mk)
    make check                # tests under ASan + UBSan; KEYSTICK_UINPUT=1 adds the uinput end-to-end test
    sudo make install PREFIX=/usr          # or: make install-flat DEST=~/.local/lib/keystick

Arch Linux: `packaging/PKGBUILD`.

Permissions: your user must be able to open `/dev/uinput`, the board's `/dev/input/event*` nodes
and its `/dev/hidraw*` config node. On most desktops the first two come with the active session;
for the hidraw node add a udev rule, for example:

    # /etc/udev/rules.d/70-keychron-k10he.rules  (only the raw-HID config interface, number 01)
    SUBSYSTEM=="hidraw", ENV{ID_VENDOR_ID}=="3434", ENV{ID_MODEL_ID}=="0ea0", ENV{ID_USB_INTERFACE_NUM}=="01", TAG+="uaccess"

Then run the daemon with your session: `examples/keystick.service` is a systemd user unit.
`keystick doctor` says what is missing.

## Presets (`~/.config/keystick/presets/*.toml`)

`[analog]` key -> `lx- lx+ ly- ly+ rx- rx+ ry- ry+ lt rt`; `[buttons]` controller button -> key (the
key keeps typing); `[shape]` `deadzone` / `full_at` / `gamma`, per target in `[shape.lx]` etc.;
`[steer] slew`; `[gate]`. Key names are those of the board's layout, lower case (`a`, `lshift`,
`kp5`, `f12`, ...).

- `examples/presets/drive.toml`: A/D steer, W throttle, S brake and a full set of pad buttons on
  keys. For racing games.
- `examples/presets/stick.toml`: WASD as an analog left stick.
- `examples/presets/gated-drive.toml`: like drive, but analog only while a game-side script says
  so (see Gates).

Copy the ones you want to `~/.config/keystick/presets/`. A preset that does not parse is listed by
`keystick status` with the reason; it never takes the others down.

## Gates

`gate.mode = "file"`: the keys are analog only while the file holds `1` and is younger than 4 s.
The game side (a mod or script) rewrites it every second, so a crashed game gives the keys back.
For games where the same keys must type on foot and be analog in a vehicle.

## Presets that follow games (optional)

`~/.config/keystick/config.toml` maps game keys to presets (`examples/config.toml`). The daemon
learns about games from a line-based Unix socket named by `$KEYSTICK_EVENT_SOCKET`: after
connecting it sends `hello keystick 1`, `sub game.start`, `sub game.quit` (one per line) and then
expects lines such as

    game.start {"key": "steam:12345"}
    game.quit {"key": "steam:12345"}

A preset switched on by a game goes off when that game quits; one switched on by hand stays.
Without the variable nothing is connected: switch presets by hand or from your launcher's hooks.

## Control socket

`$XDG_RUNTIME_DIR/keystick.sock`, one line in, one line out: `status` (JSON), `on <preset>`, `off`,
`gate on|off|auto`. Replies are `ok` or `error: <reason>`.

## Where things are

| | default | override |
|---|---|---|
| presets, config.toml | `$XDG_CONFIG_HOME/keystick` or `~/.config/keystick` | `KEYSTICK_CONFIG_DIR` |
| journal | `$XDG_STATE_HOME/keystick` or `~/.local/state/keystick` | `KEYSTICK_STATE_DIR` |

## Source layout

`src/fw.c` the firmware's packets; `src/board.c` switching keys and giving them back (journal);
`src/hidlink.c` the raw-HID link; `src/source.c` the board's input nodes; `src/mixer.c`,
`src/shape.c` axes and keys to controller state; `src/pad.c` the uinput controller;
`src/preset.c`, `src/config.c`, `src/toml.c` the files; `src/daemon.c` the daemon's logic, with
everything it touches behind `struct ks_world` so the tests drive it with a pretend board, pretend
devices and a pretend clock; `src/keystick.c` the program (socket loop, CLI).
`src/keymap.c` is generated from `data/k10he_ansi.json` by `tools/gen_keymap.py`.
`tests/data/parity.txt` holds the answers of the first (Python) implementation; `tests/test_parity.c`
replays them.

Other Keychron HE boards speak the same protocol with another key map and USB product id: a port
is a new JSON file and two constants in `src/hidlink.h`.

## License

Copyright (C) 2026 Côme Plantin-Carrenard

GPL-3.0-or-later. See LICENSE.

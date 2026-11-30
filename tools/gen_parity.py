#!/usr/bin/env python3
"""Dev script: tests/data/parity.txt, the answers of the original Python implementation.

keystick was first written in Python; the C version must give the same controller values for the
same inputs. This script ran that implementation over the presets below and random inputs
(fixed seed) and wrote one line per step; tests/test_parity.c replays them.

usage: tools/gen_parity.py <dir containing the Python package "keystick"> > tests/data/parity.txt
line:  preset-file t x y z rx ry rz keys|-  =>  lx ly rx ry lt rt buttons|-
"""
import os
import random
import sys
import tomllib

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PRESETS = ["examples/presets/drive.toml", "examples/presets/stick.toml", "tests/data/parity-a.toml"]
STICK, TRIG = 32767, 255


def main() -> int:
    sys.path.insert(0, sys.argv[1])
    from keystick import preset as preset_mod  # noqa: PLC0415
    from keystick.mixer import Mixer  # noqa: PLC0415

    rng = random.Random(20261130)
    for rel in PRESETS:
        with open(os.path.join(HERE, rel), "rb") as f:
            p = preset_mod.parse("p", tomllib.load(f))
        m = Mixer(p)
        keys = sorted(set(p.buttons.values()))
        down: set[str] = set()
        t = 0.0
        for step in range(400):
            t += rng.choice([0.0, 0.001, 0.004, 0.02, 0.25])
            axes = []
            for name in ("x", "y", "z", "rx", "ry", "rz"):
                v = rng.choice([0, 127, -127, rng.randint(-127, 127), rng.randint(-20, 20)])
                if step % 7 == 0:
                    v = rng.randint(-200, 200)  # out of range: must be clamped
                m.set_axis(name, v)
                axes.append(v)
            if keys and rng.random() < 0.5:
                k = rng.choice(keys)
                if k in down:
                    down.discard(k)
                    m.set_key(k, False)
                else:
                    down.add(k)
                    m.set_key(k, True)
            st = m.state(t)
            sticks = [int(round(max(-1.0, min(1.0, st[n])) * STICK)) for n in ("lx", "ly", "rx", "ry")]
            trigs = [int(round(max(0.0, min(1.0, st[n])) * TRIG)) for n in ("lt", "rt")]
            print(rel, repr(t), *axes, ",".join(sorted(down)) or "-", "=>", *sticks, *trigs,
                  ",".join(sorted(st["buttons"])) or "-")
    return 0


if __name__ == "__main__":
    sys.exit(main())

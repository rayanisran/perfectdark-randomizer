"""Set up a controller the game doesn't know (an N64-to-USB adapter, for one).

    python -m randomizer.controller_setup          (again: only the stick, buttons kept)
    python -m randomizer.controller_setup --all    (every button again)

The game only takes controllers SDL has a mapping for. This asks you to press
each N64 button in turn, reads what the adapter sends (through the game's own
SDL2), and writes the mapping to gamecontrollerdb.txt next to the game, where
the game loads it on start. Laid out for the game's default bindings:

    stick -> right stick (the game's turn/look stick)   C-buttons -> d-pad (move/strafe)
    A -> A   B -> B   Z -> right trigger (fire)   R -> left trigger (aim)
    L -> right shoulder   Start -> start   D-pad -> left shoulder / X / Y / back (optional)
"""

import ctypes
import os
import sys
import tkinter as tk
from pathlib import Path
from tkinter import ttk

from .launcher import game_root

STEPS = [   # (what to press, SDL mapping field, required)
    ("Press A", "a", True),
    ("Press B", "b", True),
    ("Press Z", "righttrigger", True),
    ("Press R", "lefttrigger", True),
    ("Press L", "rightshoulder", True),
    ("Press Start", "start", True),
    ("Press C-Up", "dpup", True),
    ("Press C-Down", "dpdown", True),
    ("Press C-Left", "dpleft", True),
    ("Press C-Right", "dpright", True),
    ("Push the stick all the way RIGHT", "rightx", True),
    ("Push the stick all the way DOWN", "righty", True),
    ("Press D-Pad Up (or wait to skip)", "leftshoulder", False),
    ("Press D-Pad Down (or wait to skip)", "x", False),
    ("Press D-Pad Left (or wait to skip)", "y", False),
    ("Press D-Pad Right (or wait to skip)", "back", False),
]
SKIP_AFTER_MS = 6000
AXIS_PRESS = 20000      # an axis counts as pressed past this (of 32767)
STICK_PRESS = 9000      # a stick direction: an N64 stick only reaches about 60% of a modern one
DB_NAME = "gamecontrollerdb.txt"


class SDL:
    def __init__(self, dll):
        self.l = ctypes.CDLL(str(dll))
        self.l.SDL_Init(0x200)   # SDL_INIT_JOYSTICK
        self.l.SDL_JoystickNameForIndex.restype = ctypes.c_char_p
        self.l.SDL_JoystickOpen.restype = ctypes.c_void_p
        for f in ("SDL_JoystickNumAxes", "SDL_JoystickNumButtons", "SDL_JoystickNumHats"):
            getattr(self.l, f).argtypes = [ctypes.c_void_p]
        self.l.SDL_JoystickGetAxis.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.l.SDL_JoystickGetAxis.restype = ctypes.c_int16
        self.l.SDL_JoystickGetButton.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.l.SDL_JoystickGetHat.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.l.SDL_JoystickGetHat.restype = ctypes.c_uint8

        class GUID(ctypes.Structure):
            _fields_ = [("data", ctypes.c_uint8 * 16)]
        self.l.SDL_JoystickGetDeviceGUID.restype = GUID
        self.l.SDL_JoystickGetGUIDString.argtypes = [GUID, ctypes.c_char_p, ctypes.c_int]

    def devices(self):
        out = []
        for i in range(self.l.SDL_NumJoysticks()):
            buf = ctypes.create_string_buffer(64)
            self.l.SDL_JoystickGetGUIDString(self.l.SDL_JoystickGetDeviceGUID(i), buf, 64)
            out.append((i, (self.l.SDL_JoystickNameForIndex(i) or b"Controller").decode("utf-8", "replace"),
                        buf.value.decode()))
        return out

    def state(self, js):
        self.l.SDL_JoystickUpdate()
        return ([self.l.SDL_JoystickGetAxis(js, a) for a in range(self.l.SDL_JoystickNumAxes(js))],
                [self.l.SDL_JoystickGetButton(js, b) for b in range(self.l.SDL_JoystickNumButtons(js))],
                [self.l.SDL_JoystickGetHat(js, h) for h in range(self.l.SDL_JoystickNumHats(js))])


def pressed(rest, now, axis_field, taken=()):
    """What changed from the resting state: 'b3', 'h0.4', '+a2', '-a2' (or 'a2' /
    'a2~' for a stick axis: the axis that moved the most, so a push a little off
    straight still picks the right one; never an axis in `taken`)."""
    raxes, rbuttons, rhats = rest
    axes, buttons, hats = now
    if axis_field:
        moved = [(abs(v - r), a, v > r) for a, (r, v) in enumerate(zip(raxes, axes)) if a not in taken]
        if moved:
            d, a, up = max(moved)
            if d > STICK_PRESS:
                return f"a{a}" if up else f"a{a}~"
        return None
    for b, (r, v) in enumerate(zip(rbuttons, buttons)):
        if v and not r:
            return f"b{b}"
    for h, (r, v) in enumerate(zip(rhats, hats)):
        if v and v != r:
            return f"h{h}.{v}"
    for a, (r, v) in enumerate(zip(raxes, axes)):
        if abs(v - r) > AXIS_PRESS:
            if axis_field:   # a stick: right / down must read positive
                return f"a{a}" if v > r else f"a{a}~"
            return f"+a{a}" if v > r else f"-a{a}"
    return None


class Setup(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Controller setup")
        self.resizable(False, False)
        self.root_dir = game_root()
        self.sdl = SDL(self.root_dir / "SDL2.dll")
        self.text = tk.StringVar()
        self.sub = tk.StringVar()
        ttk.Label(self, textvariable=self.text, font=("Segoe UI", 16, "bold")).grid(row=0, column=0, padx=30, pady=(24, 6))
        ttk.Label(self, textvariable=self.sub, foreground="#555").grid(row=1, column=0, padx=30, pady=(0, 20))
        devs = self.sdl.devices()
        if not devs:
            self.text.set("No controller found")
            self.sub.set("Plug it in and open this again.")
            return
        self.index, self.name, self.guid = devs[0]
        self.js = self.sdl.l.SDL_JoystickOpen(self.index)
        self.map, self.step, self.waiting = {}, 0, False
        self.steps = STEPS
        saved = self.saved_mapping()
        if saved and "--all" not in sys.argv:
            # set up before: keep the buttons, only the stick again
            self.map = {k: v for k, v in saved.items() if k not in ("rightx", "righty")}
            self.steps = [s for s in STEPS if s[1] in ("rightx", "righty")]
        self.after(400, self.begin_step)

    def saved_mapping(self):
        db = self.root_dir / DB_NAME
        if not db.exists():
            return None
        for line in db.read_text(encoding="utf-8").splitlines():
            if line.startswith(self.guid):
                parts = line.split(",")[2:]
                return dict(p.split(":", 1) for p in parts if ":" in p and not p.startswith("platform"))
        return None

    def begin_step(self):
        if self.step >= len(self.steps):
            return self.finish()
        what, field, required = self.steps[self.step]
        self.text.set(what)
        self.sub.set(f"{self.name}  -  {self.step + 1} of {len(self.steps)}")
        self.rest = self.sdl.state(self.js)
        self.started = 0
        self.poll()

    def poll(self):
        what, field, required = self.steps[self.step]
        now = self.sdl.state(self.js)
        taken = {int(v.strip("a~")) for k, v in self.map.items() if k in ("rightx", "righty")}
        stick = field in ("rightx", "righty")
        hit = pressed(self.rest, now, stick, taken)
        if stick:   # show how far it reads, so a push that isn't far enough is visible
            moves = [abs(v - r) for v, r in zip(now[0], self.rest[0])]
            far = max(moves) if moves else 0
            self.sub.set(f"{self.name}  -  {self.step + 1} of {len(self.steps)}  -  stick {min(100, far * 100 // STICK_PRESS)}%")
        if hit and hit not in self.map.values():
            self.map[field] = hit
            self.wait_release()
            return
        self.started += 30
        if not required and self.started > SKIP_AFTER_MS:
            self.step += 1
            self.begin_step()
            return
        self.after(30, self.poll)

    def wait_release(self):
        """next step once everything is back at rest"""
        if pressed(self.rest, self.sdl.state(self.js), False):
            self.after(30, self.wait_release)
            return
        self.step += 1
        self.after(250, self.begin_step)

    def finish(self):
        fields = ",".join(f"{k}:{v}" for k, v in self.map.items())
        line = f"{self.guid},{self.name} (N64 adapter),{fields},platform:Windows,"
        db = self.root_dir / DB_NAME
        old = [l for l in db.read_text(encoding="utf-8").splitlines() if not l.startswith(self.guid)] if db.exists() else []
        db.write_text("\n".join(old + [line]) + "\n", encoding="utf-8")
        self.text.set("Done")
        self.sub.set("Saved. Start the game and your controller works.")
        print(line)


def main():
    Setup().mainloop()


if __name__ == "__main__":
    main()

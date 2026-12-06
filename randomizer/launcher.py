"""Perfect Dark Randomizer launcher: pick settings or paste a race code, play.

    python -m randomizer.launcher          (or the bundled "Perfect Dark Randomizer" app)

Same window as the GoldenEye randomizer's launcher. Settings the game doesn't
act on yet are shown greyed out, at their GoldenEye defaults, so the layout and
the race codes stay the same as they get built.

Looks for the game next to itself: the bundle layout (pd.x86_64[.exe], data/
and rando/ in one folder) or the dev tree (build/).
"""

import json
import os
import struct
import subprocess
import sys
import threading
import tkinter as tk
import webbrowser
from pathlib import Path
from tkinter import messagebox, ttk

from . import generate as gen
from . import updater
from .version import RELEASE

APP_TITLE = "Perfect Dark Randomizer"
DIFF_LABELS = gen.DIFF_LABELS
TIERS = [("easy", "Easy", "no tricks needed"),
         ("advanced", "Advanced", "known tricks may be needed")]
NOTE = "#555"
PREFS_FILE = "launcher.json"   # in rando/: this player's launcher choices
ALERT = "#c00000"
WRAP = 720   # pixels: the current-seed summary wraps here instead of widening the window
ROM_NAME = "pd.ntsc-final.z64"
DROP_NORMAL, DROP_RANDOM = "Normal", "Random"   # ammo in dropped guns: the game's own amounts / random


def exe_name():
    return "pd.x86_64.exe" if os.name == "nt" else "pd.x86_64"


def game_root():
    """Folder holding the game executable (and data/ with the ROM, rando/ with the seeds)."""
    here = Path(sys.executable).parent if getattr(sys, "frozen", False) else Path(__file__).resolve().parent.parent
    for cand in (here, here / "build", here.parent, Path.cwd(), Path.cwd() / "build"):
        if (cand / exe_name()).exists():
            return cand
    return here / "build" if not getattr(sys, "frozen", False) else here


def read_progress(rando):
    """(levels beaten, levels total, items found, items total, letters found as
    "S K _ _ _ _" or None) from seed.bin and its save, or None."""
    seed_path = rando / "seed.bin"
    if not seed_path.exists():
        return None
    b = seed_path.read_bytes()
    if b[:4] != b"PDRS":
        return None
    flags, lo, hi = struct.unpack_from("<III", b, 8)
    nbonus = b[23]
    nitems, nplaced = struct.unpack_from("<HH", b, 32)
    pbase = 36 + nitems * 64
    placed = {struct.unpack_from("<H", b, pbase + i * 6 + 4)[0] for i in range(nplaced)}
    letters = {b[36 + i * 64 + 4]: i for i in range(nitems) if b[36 + i * 64 + 1] == 2}
    save = rando / f"save-{hi:08x}{lo:08x}-{flags:x}.bin"
    words = (nitems + 31) // 32
    found_bits, beaten = [0] * words, 0
    if save.exists():
        s = save.read_bytes()
        if s[:4] == b"PDRV" and len(s) >= 12 + words * 4 and struct.unpack_from("<H", s, 6)[0] == nitems:
            found_bits = list(struct.unpack_from(f"<{words}I", s, 8))
            beaten = struct.unpack_from("<I", s, 8 + words * 4)[0]

    def found(i):
        return found_bits[i >> 5] >> (i & 31) & 1

    code = " ".join(c if n in letters and found(letters[n]) else "_"
                    for n, c in enumerate(gen.GOAL_WORD)) if letters else None
    return (bin(beaten).count("1"), len(gen.CHAIN) + nbonus, sum(1 for i in placed if found(i)), len(placed), code)


class ProgressWindow(tk.Toplevel):
    """A bar, the percentage and the time left; nothing else."""

    def __init__(self, master, title):
        super().__init__(master)
        self.title(title)
        self.resizable(False, False)
        self.protocol("WM_DELETE_WINDOW", lambda: None)   # runs to the end
        self.bar = ttk.Progressbar(self, length=320, maximum=1000)
        self.bar.grid(row=0, column=0, padx=16, pady=(16, 6))
        self.text = tk.StringVar(value="0%")
        ttk.Label(self, textvariable=self.text).grid(row=1, column=0, pady=(0, 14))
        self.start, self.last = None, 0.0
        if master is not None and master.winfo_viewable():
            self.transient(master)
            self.geometry(f"+{master.winfo_rootx() + 120}+{master.winfo_rooty() + 120}")
            self.grab_set()

    def set(self, fraction):
        import time
        fraction = max(self.last, min(fraction, 1.0))
        self.last = fraction
        now = time.monotonic()
        if self.start is None and fraction > 0:
            self.start = (now, fraction)
        self.bar["value"] = fraction * 1000
        text = f"{fraction * 100:.0f}%"
        if self.start and fraction < 1.0 and now - self.start[0] > 1.0 and fraction > self.start[1]:
            left = (now - self.start[0]) / (fraction - self.start[1]) * (1.0 - fraction)
            text += f"  -  about {left:.0f} s left" if left < 90 else f"  -  about {left / 60:.0f} min left"
        self.text.set(text)


def finish_update(root, pid):
    """Run by the freshly downloaded launcher: replace the old copy's files,
    then open it (see updater.py)."""
    staged = Path(sys.executable).parent if getattr(sys, "frozen", False) else Path(__file__).resolve().parent.parent
    app = tk.Tk()
    app.withdraw()
    bar = ProgressWindow(app, f"Updating to {RELEASE}")
    progress, out = [0.0], {}

    def work():
        try:
            updater.wait_for_exit(pid)
            updater.apply(staged, root, lambda f: progress.__setitem__(0, f))
        except Exception as e:
            out["error"] = e

    t = threading.Thread(target=work, daemon=True)
    t.start()

    def poll():
        bar.set(progress[0])
        if t.is_alive():
            app.after(100, poll)
            return
        if "error" in out and not isinstance(out["error"], updater.FilesInUse):
            messagebox.showerror(APP_TITLE, f"The update didn't work: {out['error']}", parent=bar)
        exe = updater.launcher_in(root)   # the updated copy, or the old one untouched when it failed
        if exe:
            updater.start_detached([exe, "--cleanup", Path(root) / updater.STAGE_DIR], cwd=root)
        app.destroy()

    app.after(100, poll)
    app.mainloop()


class Launcher(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title(f"{APP_TITLE} {RELEASE}")
        self.resizable(False, False)
        self.root = game_root()
        self.rando = self.root / "rando"

        self.diff = tk.StringVar(value="agent")
        self.bonus = tk.BooleanVar(value=True)
        self.tier = tk.StringVar(value="easy")
        self.containers = tk.BooleanVar(value=False)
        self.ammo_crates = tk.BooleanVar(value=False)
        self.handover = tk.BooleanVar(value=False)
        self.mirror = tk.StringVar(value="off")
        self.drop_ammo = tk.StringVar(value=DROP_NORMAL)
        self.armor_respawn = tk.BooleanVar(value=False)
        self.jp_armor = tk.BooleanVar(value=False)
        self.jp_autoaim = tk.BooleanVar(value=False)
        self.show_timer = tk.BooleanVar(value=self.load_prefs().get("show_timer", True))
        self.show_timer.trace_add("write", lambda *_: self.save_prefs(show_timer=self.show_timer.get()))
        self.new_locks = tk.IntVar(value=0)
        self.glow_items = tk.BooleanVar(value=True)
        self.carriers = tk.StringVar(value="greyer")
        self.placement = tk.StringVar(value="original")
        self.goal = tk.StringVar(value="letters")
        self.seed_text = tk.StringVar()
        self.race_text = tk.StringVar()
        self.status = tk.StringVar()

        self.columnconfigure(0, weight=1)
        self.build_settings().grid(row=0, column=0, sticky="nsew", padx=8, pady=(6, 2))

        cur = ttk.LabelFrame(self, text="Current seed")
        cur.grid(row=2, column=0, sticky="nsew", padx=8, pady=2)
        cur.columnconfigure(3, weight=1)
        ttk.Label(cur, textvariable=self.status, justify="left", wraplength=WRAP).grid(
            row=0, column=0, columnspan=6, sticky="w", padx=8, pady=(2, 4))
        ttk.Button(cur, text="Copy race code", command=self.copy_code).grid(row=1, column=0, sticky="w", padx=(8, 4), pady=(0, 6))
        ttk.Button(cur, text="Spoiler log...", command=self.open_spoiler).grid(row=1, column=1, sticky="w", padx=(0, 4), pady=(0, 6))
        ttk.Button(cur, text="Load N64 ROM", state="disabled").grid(row=1, column=2, sticky="w", padx=(0, 4), pady=(0, 6))
        ttk.Button(cur, text="Stats", state="disabled").grid(row=1, column=3, sticky="w", pady=(0, 6))
        ttk.Button(cur, text="PLAY", command=self.play).grid(row=1, column=5, sticky="e", padx=8, pady=(0, 6))

        note = ("Each level opens when you find its clearance, or when you beat the level before it.\n"
                "Each special mission opens when you beat the level it follows.\n"
                "The Skedar King's shrine stays locked until you have every SKEDAR letter.")
        self.note = ttk.Label(self, text=note, foreground=NOTE)
        self.note.grid(row=4, column=0, sticky="w", padx=12, pady=(2, 8))
        self.goal.trace_add("write", lambda *_: self.note.configure(text=note if self.goal.get() == "letters" else
                                                                     note.rsplit("\n", 1)[0]))

        self.game = None
        self.build_update_row()
        self.refresh()

    def build_settings(self):
        """New-seed settings in two columns of group boxes, seed entry below."""
        outer = ttk.LabelFrame(self, text="New seed")
        left, right = ttk.Frame(outer), ttk.Frame(outer)
        left.grid(row=0, column=0, sticky="nsew", padx=(6, 3))
        right.grid(row=0, column=1, sticky="nsew", padx=(3, 6))
        gap = dict(sticky="nsew", pady=(0, 4))
        later = dict(state="disabled")   # a GoldenEye setting that isn't built for Perfect Dark yet

        box = ttk.LabelFrame(left, text="Difficulty")
        box.grid(row=0, column=0, **gap)
        for i, (key, label) in enumerate(DIFF_LABELS.items()):
            ttk.Radiobutton(box, text=label, value=key, variable=self.diff).grid(row=0, column=i, sticky="w", padx=(8, 4), pady=2)

        box = ttk.LabelFrame(left, text="Logic")
        box.grid(row=1, column=0, **gap)
        for r, (key, label, help_text) in enumerate(TIERS):
            ttk.Radiobutton(box, text=label, value=key, variable=self.tier,
                            ).grid(row=r, column=0, sticky="w", padx=8)   # Advanced = Easy + known tricks
            ttk.Label(box, text=help_text, foreground=NOTE).grid(row=r, column=1, sticky="w", padx=(0, 8))

        box = ttk.LabelFrame(left, text="Items")
        box.grid(row=2, column=0, **gap)
        ttk.Label(box, text="Item locations").grid(row=0, column=0, sticky="w", padx=8)
        for i, key in enumerate(gen.PLACEMENTS):
            ttk.Radiobutton(box, text=gen.PLACEMENT_LABELS[key], value=key, variable=self.placement,
                            ).grid(row=0, column=1 + i, sticky="w", padx=(0, 8))
        ttk.Checkbutton(box, text="Shuffle ammo crates too", variable=self.ammo_crates).grid(
            row=1, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Hide items inside crates and barrels (boxsanity)", variable=self.containers).grid(
            row=2, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Label(box, text="Ammo in dropped guns").grid(row=3, column=0, columnspan=2, sticky="w", padx=8, pady=(0, 4))
        ttk.Spinbox(box, values=[DROP_NORMAL] + [str(n) for n in gen.DROP_AMMO_RANGE] + [DROP_RANDOM],
                    textvariable=self.drop_ammo, width=8, wrap=True).grid(row=3, column=2, sticky="w", pady=(0, 4))

        box = ttk.LabelFrame(left, text="Handicaps")
        box.grid(row=3, column=0, **gap)
        ttk.Checkbutton(box, text="Body armors respawn when you re-enter a level", variable=self.armor_respawn,
                        **later).grid(row=0, column=0, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Use JP BAs", variable=self.jp_armor, **later).grid(row=1, column=0, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Use JP auto-aim", variable=self.jp_autoaim, **later).grid(
            row=2, column=0, sticky="w", padx=8, pady=(0, 4))

        box = ttk.LabelFrame(right, text="Goal and locks")
        box.grid(row=0, column=0, **gap)
        for r, key in enumerate(gen.GOALS):
            ttk.Radiobutton(box, text=gen.GOAL_LABELS[key], value=key, variable=self.goal).grid(
                row=r, column=0, columnspan=2, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Include the special missions", variable=self.bonus).grid(
            row=3, column=0, columnspan=2, sticky="w", padx=8)
        ttk.Label(box, text="Extra locks on normally open doors").grid(row=4, column=0, sticky="w", padx=8, pady=(0, 4))
        ttk.Spinbox(box, from_=0, to=gen.NEW_LOCKS_MAX, textvariable=self.new_locks, width=4, state="readonly").grid(
            row=4, column=1, sticky="w", padx=(0, 8), pady=(0, 4))

        box = ttk.LabelFrame(right, text="Mirror mode (PC only)")
        box.grid(row=1, column=0, **gap)
        for i, key in enumerate(gen.MIRRORS):
            ttk.Radiobutton(box, text=gen.MIRROR_LABELS[key], value=key, variable=self.mirror).grid(
                row=0, column=i, sticky="w", padx=(8, 0), pady=2)

        box = ttk.LabelFrame(right, text="Display")
        box.grid(row=2, column=0, **gap)
        ttk.Checkbutton(box, text="Keys and gadgets glow gold until you pick them up", variable=self.glow_items).grid(
            row=0, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Announce carried items when a level starts", variable=self.handover).grid(
            row=1, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Label(box, text="Guards carrying an item").grid(row=2, column=0, sticky="w", padx=8, pady=(0, 4))
        for i, key in enumerate(gen.CARRIERS):
            ttk.Radiobutton(box, text=gen.CARRIER_LABELS[key], value=key, variable=self.carriers).grid(
                row=2, column=1 + i, sticky="w", padx=(0, 8))
        ttk.Checkbutton(box, text="Display seed timer in game", variable=self.show_timer).grid(
            row=3, column=0, columnspan=3, sticky="w", padx=8, pady=(0, 4))

        for col in (left, right):
            col.columnconfigure(0, weight=1)
        seed = ttk.Frame(outer)
        seed.grid(row=1, column=0, sticky="ew", padx=(6, 3), pady=(2, 6))
        ttk.Label(seed, text="Seed (blank = random)").grid(row=0, column=0, sticky="w", padx=(2, 6))
        ttk.Entry(seed, textvariable=self.seed_text, width=16).grid(row=0, column=1, sticky="ew")
        seed.columnconfigure(1, weight=1)
        ttk.Button(seed, text="Generate", command=self.generate_new).grid(row=0, column=2, sticky="e", padx=(6, 0))
        race = ttk.Frame(outer)
        race.grid(row=1, column=1, sticky="ew", padx=(3, 6), pady=(2, 6))
        ttk.Label(race, text="Race code").grid(row=0, column=0, sticky="w", padx=(2, 6))
        ttk.Entry(race, textvariable=self.race_text, width=16).grid(row=0, column=1, sticky="ew")
        race.columnconfigure(1, weight=1)
        ttk.Button(race, text="Load race seed", command=self.generate_race).grid(row=0, column=2, sticky="e", padx=(6, 0))
        return outer

    # ------------------------------------------------------------ updates

    def build_update_row(self):
        """Bottom-right corner: this copy's version and the update button. The
        check runs once at start; a newer release turns both red."""
        row = ttk.Frame(self)
        row.grid(row=5, column=0, sticky="e", padx=8, pady=(0, 6))
        self.update_text = tk.StringVar(value=f"Version {RELEASE}")
        self.update_label = ttk.Label(row, textvariable=self.update_text, foreground=NOTE)
        self.update_label.grid(row=0, column=0, padx=(0, 6))
        style = ttk.Style(self)
        style.configure("Update.TButton", foreground=ALERT)
        style.map("Update.TButton", foreground=[("!disabled", ALERT)])
        self.update_button = ttk.Button(row, text="Check for updates", command=self.check_updates)
        self.update_button.grid(row=0, column=1)
        self.update_release = None
        self.update_busy = False
        self.check_updates(quiet=True)
        self.watch_game()

    def game_running(self):
        return self.game is not None and self.game.poll() is None

    def watch_game(self):
        """Never interrupt a run: updating is off while the game is open, and
        the progress line follows the save while you play."""
        busy = self.game_running()
        if busy != self.update_button.instate(["disabled"]):
            self.update_button.state(["disabled"] if busy else ["!disabled"])
        if busy or getattr(self, "_game_was_running", False):
            self.refresh()
        self._game_was_running = busy
        self.after(1000, self.watch_game)

    def run_in_background(self, work, done, tick=None):
        """work() in a thread; done(result, error) back on the Tk thread."""
        out = {}

        def run():
            try:
                out["result"] = work()
            except Exception as e:   # network, disk, a damaged download...
                out["error"] = e

        t = threading.Thread(target=run, daemon=True)
        t.start()

        def poll():
            if t.is_alive():
                if tick:
                    tick()
                self.after(200, poll)
            else:
                done(out.get("result"), out.get("error"))

        self.after(200, poll)

    def check_updates(self, quiet=False):
        if updater.is_newer(self.update_release):
            self.get_update()
            return
        if self.update_busy:
            return
        self.update_busy = True
        if not quiet:
            self.update_text.set("Checking for updates...")

        def done(rel, err):
            self.update_busy = False
            if err is not None:
                self.update_text.set(f"Version {RELEASE}" if quiet else
                                     f"Version {RELEASE}: couldn't reach GitHub to check")
            elif updater.is_newer(rel):
                self.update_release = rel
                self.update_text.set(f"New update available: {rel.tag}")
                self.update_label.configure(foreground=ALERT)
                self.update_button.configure(text=f"Get {rel.tag}", style="Update.TButton")
                if os.environ.get("PD_RANDO_UPDATE_AUTOCLICK"):   # testing: updater.py PD_RANDO_UPDATE_FEED
                    self.get_update()
            else:
                self.update_text.set(f"Version {RELEASE}" if quiet else f"Version {RELEASE}: up to date")

        self.run_in_background(updater.latest, done)

    def get_update(self):
        """One click: download with a progress bar, then the new version
        replaces this one in the same folder and opens."""
        rel = self.update_release
        if not getattr(sys, "frozen", False):
            webbrowser.open(rel.page)   # running from the source code: nothing to replace
            return
        if self.game_running():
            return   # the button is greyed out while the game runs (watch_game)
        bar = ProgressWindow(self, f"Updating to {rel.tag}")
        progress = [0.0]

        def done(staged, err):
            if err is not None:
                bar.destroy()
                messagebox.showerror(APP_TITLE, f"The update didn't work: {err}")
                return
            bar.set(1.0)
            exe = updater.launcher_in(staged)
            updater.start_detached([exe, "--finish-update", self.root, os.getpid()], cwd=staged)
            self.destroy()

        self.run_in_background(lambda: updater.stage(rel, self.root, lambda f: progress.__setitem__(0, f)),
                               done, lambda: bar.set(progress[0]))

    def load_prefs(self):
        try:
            return json.loads((self.rando / PREFS_FILE).read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def save_prefs(self, **changes):
        prefs = self.load_prefs()
        prefs.update(changes)
        try:
            self.rando.mkdir(parents=True, exist_ok=True)
            (self.rando / PREFS_FILE).write_text(json.dumps(prefs, indent=2), encoding="utf-8")
        except OSError:
            pass   # a preference, not worth an error box

    # -------------------------------------------------------------- actions

    def settings(self):
        return gen.Settings(difficulty=self.diff.get(), bonus=self.bonus.get(), tier=self.tier.get(),
                            containers=self.containers.get(), show_handover=self.handover.get(),
                            new_locks=int(self.new_locks.get()), glow_items=self.glow_items.get(),
                            carriers=self.carriers.get(), placement=self.placement.get(), goal=self.goal.get(),
                            mirror=self.mirror.get(), drop_ammo=self.ammo_drop(),
                            armor_respawn=self.armor_respawn.get(), jp_armor=self.jp_armor.get(),
                            jp_autoaim=self.jp_autoaim.get(), ammo_crates=self.ammo_crates.get())

    def ammo_drop(self):
        """Normal (the game's own amounts), Random, or a typed 1-30."""
        text = self.drop_ammo.get().strip().lower()
        if text.startswith("r"):
            self.drop_ammo.set(DROP_RANDOM)
            return gen.DROP_AMMO_RANDOM
        try:
            n = min(max(int(text), gen.DROP_AMMO_RANGE.start), gen.DROP_AMMO_RANGE.stop - 1)
        except ValueError:
            self.drop_ammo.set(DROP_NORMAL)
            return gen.DROP_AMMO
        self.drop_ammo.set(str(n))
        return n

    def run(self, seed, settings):
        if self.game_running():
            messagebox.showinfo(APP_TITLE, "Close the game first: it has the current seed loaded.")
            return
        if (self.rando / "seed.bin").exists() and not messagebox.askyesno(
                APP_TITLE, "Replace the current seed? Its progress stays saved, but the game will load the new one."):
            return
        self.config(cursor="watch")
        self.update()
        try:
            res = gen.generate(seed, settings)
            gen.write(res, self.rando)
        except gen.GenerationError as e:
            messagebox.showerror(APP_TITLE, f"Could not build that seed: {e}")
        finally:
            self.config(cursor="")
        self.refresh()

    def generate_new(self):
        text = self.seed_text.get().strip()
        try:
            seed = int(text) if text else gen.new_seed()
        except ValueError:
            messagebox.showerror(APP_TITLE, "The seed has to be a whole number (or blank for a random one).")
            return
        self.run(seed, self.settings())

    def generate_race(self):
        try:
            seed, settings = gen.parse_race_code(self.race_text.get())
        except (ValueError, IndexError) as e:
            messagebox.showerror(APP_TITLE, f"That race code doesn't work here: {e}")
            return
        self.run(seed, settings)

    def current(self):
        p = self.rando / "current.txt"
        if not p.exists():
            return None, None
        lines = p.read_text(encoding="utf-8").splitlines()
        return (lines + ["", ""])[0], (lines + ["", ""])[1]

    def refresh(self):
        code, words = self.current()
        if not code:
            self.status.set("No seed yet: generate one or load a race code.")
            return
        try:
            _, s = gen.parse_race_code(code)
            desc = gen.describe(s)
        except ValueError:
            desc = "(made by a different randomizer version)"
        text = f"Race code:  {code}\nCheck words:  {words}\n{desc}"
        prog = read_progress(self.rando)
        if prog:
            text += f"\nProgress: {prog[0]} of {prog[1]} levels beaten, {prog[2]} of {prog[3]} items found"
            if prog[4]:
                text += f", letters {prog[4]}"
        if text != self.status.get():
            self.status.set(text)

    def copy_code(self):
        code, words = self.current()
        if code:
            self.clipboard_clear()
            self.clipboard_append(code)
            messagebox.showinfo(APP_TITLE, f"Copied {code}\n\nBoth racers should see the check words:\n{words}")

    def open_spoiler(self):
        code, _ = self.current()
        path = self.rando / f"spoiler-{code}.txt" if code else None
        if not path or not path.exists():
            messagebox.showinfo(APP_TITLE, "No spoiler log for this seed.")
            return
        if messagebox.askyesno(APP_TITLE, "Open the spoiler log? It shows where every item is."):
            if os.name == "nt":
                os.startfile(path)
            else:
                subprocess.Popen(["xdg-open", str(path)])

    def play(self):
        exe = self.root / exe_name()
        if not exe.exists():
            messagebox.showerror(APP_TITLE, f"Can't find the game ({exe_name()}) in {self.root}.")
            return
        rom = self.root / "data" / ROM_NAME
        if not rom.exists():
            messagebox.showerror(APP_TITLE, "Put your Perfect Dark US ROM (NTSC 1.1) in the data folder as\n"
                                            f"{rom}")
            return
        if not (self.rando / "seed.bin").exists():
            messagebox.showinfo(APP_TITLE, "Generate a seed or load a race code first.")
            return
        if self.game_running():
            messagebox.showinfo(APP_TITLE, "The game is already running.")
            return
        env = dict(os.environ, PD_RANDO_TIMER="1" if self.show_timer.get() else "0")
        self.game = subprocess.Popen([str(exe)], cwd=str(self.root), env=env)


def selftest(path):
    """--selftest FILE: generate one seed, no window."""
    try:
        res = gen.generate(1, gen.Settings())
        Path(path).write_text(f"ok {res['code']}\n")
    except Exception as e:   # report anything, this runs without a console
        Path(path).write_text(f"fail {e!r}\n")


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--selftest":
        selftest(sys.argv[2])
        return
    if len(sys.argv) > 3 and sys.argv[1] == "--finish-update":
        finish_update(Path(sys.argv[2]), int(sys.argv[3]))
        return
    if len(sys.argv) > 2 and sys.argv[1] == "--cleanup":
        threading.Thread(target=updater.cleanup, args=(sys.argv[2],), daemon=True).start()
    Launcher().mainloop()


if __name__ == "__main__":
    main()

"""Perfect Dark Randomizer launcher: pick settings or paste a race code, play.

    python -m randomizer.launcher          (or the bundled "Perfect Dark Randomizer" app)

Same window as the GoldenEye randomizer's launcher.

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
from tkinter import font as tkfont
from tkinter import filedialog, messagebox, ttk

from . import generate as gen
from . import bugreport, n64rom
from . import stats as runstats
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


def seed_items(b):
    """{item number: (kind, name)} of a seed.bin, for the stats window."""
    out = {}
    for i in range(struct.unpack_from("<H", b, 32)[0]):
        rec = b[36 + i * 64:100 + i * 64]
        kind = "clearance" if rec[1] == 1 else "letter" if rec[1] == 2 else "armor" if rec[5] == 0x15 else "item"
        name = rec[32:].split(b"\0")[0].decode("ascii", "replace")
        out[i] = (kind, name[:1].upper() + name[1:])
    return out


class StatsWindow(tk.Toplevel):
    """A finished (or ongoing) run at a glance: four numbers, the SKEDAR
    letters on a timeline, and time per level.

    Everything is placed from measured text sizes, so bigger fonts (Linux,
    display scaling) push things apart instead of drawing them on top of
    each other.  Pickups close together in a level share one icon per kind
    with a count; hovering it lists them all."""

    W = 680
    BG, INK, DIM, LINE = "#ffffff", "#1d1d1f", "#8a8a8e", "#e3e3e6"
    GOLD, BAR, DONE, RED = "#d4a017", "#c3ccd6", "#7cc47f", "#e0453a"
    CLEAR, ARMOR, ITEM = "#3b7dd8", "#1f9e8f", "#4a5260"
    R = 13      # radius of a timeline letter disc
    STEP = 17   # pickups closer than this (pixels) on a level bar are drawn as one group

    def __init__(self, master, run, found, total, code, items=None):
        super().__init__(master)
        self.title("Seed stats")
        self.items = items or {}
        self.resizable(False, False)
        self.configure(background=self.BG)
        families = set(tkfont.families(self))
        fam = "Segoe UI" if "Segoe UI" in families else tkfont.nametofont("TkDefaultFont").actual("family")
        sym = "Segoe UI Symbol" if "Segoe UI Symbol" in families else fam
        font = lambda size, weight="normal": tkfont.Font(self, family=fam, size=size, weight=weight)
        self.f_title, self.f_big, self.f_text = font(13, "bold"), font(24, "bold"), font(9)
        self.f_small, self.f_small_bold, self.f_letter = font(8), font(8, "bold"), font(11, "bold")
        self.f_glyph = font(7, "bold")
        self.f_flag = tkfont.Font(self, family=sym, size=15)
        c = tk.Canvas(self, width=self.W, height=400, background=self.BG, highlightthickness=0)
        c.pack()
        self.c = c
        x0, x1 = 28, self.W - 28
        small_h = self.f_small.metrics("linespace")

        # header
        head = c.create_text(x0, 16, anchor="nw", text="SEED COMPLETE" if run.finished_at is not None else "SEED IN PROGRESS",
                             fill=self.INK, font=self.f_title)
        hb = c.bbox(head)
        c.create_text(x1, (hb[1] + hb[3]) / 2, anchor="e", text=code, fill=self.DIM, font=self.f_text)
        y = hb[3] + 16

        # four numbers, each with its label underneath
        pct = round(100 * found / total) if total else None
        beaten = sum(1 for lv in run.levels.values() if lv.beaten)
        letters, finish, span = run.timeline()
        tiles = [(runstats.clock(run.run_total), "time") if run.run_total else (runstats.clock(run.seconds), "play time"),
                 (str(run.deaths), "deaths"),
                 (f"{pct}%" if pct is not None else str(found), f"{found} / {total} items" if total else "items"),
                 (str(beaten), "levels beaten")]
        tw = (x1 - x0) / len(tiles)
        bottom = y
        for i, (big, small) in enumerate(tiles):
            cx = x0 + tw * i + tw / 2
            colour = self.RED if small == "deaths" and run.deaths else self.INK
            b = c.create_text(cx, y, anchor="n", text=big, fill=colour, font=self.f_big)
            t = c.create_text(cx, c.bbox(b)[3] + 1, anchor="n", text=small, fill=self.DIM, font=self.f_text)
            bottom = max(bottom, c.bbox(t)[3])
        y = bottom
        if pct is not None:   # a thin bar under the item count
            i = 2
            bx0, bx1 = x0 + tw * i + tw * 0.2, x0 + tw * (i + 1) - tw * 0.2
            c.create_rectangle(bx0, y + 5, bx1, y + 8, fill=self.LINE, width=0)
            c.create_rectangle(bx0, y + 5, bx0 + (bx1 - bx0) * found / total, y + 8, fill=self.GOLD, width=0)
            y += 8
        y += 16
        c.create_line(x0, y, x1, y, fill=self.LINE)
        y += 14

        # SKEDAR timeline: discs never overlap, times go below or (if crowded) above
        R, gap = self.R, 2 * self.R + 4
        end = max(finish or 0, span or 0, max((t for _, t in letters), default=0), 1)
        lx0, lx1 = x0 + R + 2, x1 - 40
        xs = [lx0 + (lx1 - lx0) * t / end for _, t in letters]
        for i in range(1, len(xs)):
            xs[i] = max(xs[i], xs[i - 1] + gap)
        if xs and xs[-1] > lx1:   # pushed past the end: squeeze back from the right
            xs[-1] = lx1
            for i in range(len(xs) - 2, -1, -1):
                xs[i] = min(xs[i], xs[i + 1] - gap)
        fx = lx0 + (lx1 - lx0) * finish / end if finish is not None else None
        if fx is not None and xs:
            fx = max(fx, xs[-1] + R + 2)
        labels = [(x, runstats.clock(t), self.DIM, self.f_small, "center") for (_, t), x in zip(letters, xs)]
        if fx is not None:
            labels.append((fx + 6, runstats.clock(finish), self.DONE, self.f_small_bold, "w"))
        lane_right, lane_of = [float("-inf"), float("-inf")], []    # lane 0 below the line, 1 above
        for x, text, _, f, how in labels:
            w = f.measure(text)
            left = x - w / 2 if how == "center" else x
            lane = next((k for k in (0, 1) if lane_right[k] + 6 <= left), 0 if lane_right[0] <= lane_right[1] else 1)
            lane_right[lane] = left + w
            lane_of.append(lane)
        cy = y + R + (small_h + 4 if 1 in lane_of else 0)
        c.create_line(lx0, cy, lx1, cy, fill=self.LINE, width=3, capstyle="round")
        if xs:   # lines first, so the letter discs sit on top of them
            c.create_line(lx0, cy, xs[-1], cy, fill=self.GOLD, width=3)
        if fx is not None:
            c.create_line(xs[-1] if xs else lx0, cy, fx, cy, fill=self.DIM, width=1, dash=(3, 3))
            c.create_text(fx + 6, cy, anchor="w", text="⚑", fill=self.DONE, font=self.f_flag)
        for (letter, _), x in zip(letters, xs):
            c.create_oval(x - R, cy - R, x + R, cy + R, fill=self.GOLD, outline=self.BG, width=2)
            c.create_text(x, cy, text=letter, fill="#ffffff", font=self.f_letter)
        for (x, text, colour, f, how), lane in zip(labels, lane_of):
            ly = cy + R + 3 if lane == 0 else cy - R - 3
            anchor = ("n" if lane == 0 else "s") if how == "center" else ("nw" if lane == 0 else "sw")
            c.create_text(x, ly, anchor=anchor, text=text, fill=colour, font=f)
        y = cy + R + 3 + small_h + 14
        c.create_line(x0, y, x1, y, fill=self.LINE)

        # time per level, with what was found there and when
        levels_shown = sorted(run.levels.values(), key=lambda lv: -lv.seconds)
        row = max(26, self.f_text.metrics("linespace") + 12)
        y += 10 + row / 2
        longest = max((lv.seconds for lv in levels_shown), default=1) or 1
        nx = x0 + max((self.f_text.measure(lv.name) for lv in levels_shown), default=60)
        bx0, bx1 = nx + 10, x1 - 118
        for lv in levels_shown:
            c.create_text(nx, y, anchor="e", text=lv.name, fill=self.INK, font=self.f_text)
            bw = max((bx1 - bx0) * lv.seconds / longest, 2)
            c.create_rectangle(bx0, y - 4, bx0 + bw, y + 4, fill=self.DONE if lv.beaten else self.BAR, width=0)
            right = self.pickups(lv, bx0, bw, y)
            t = c.create_text(max(bx0 + bw, right) + 8, y, anchor="w", text=runstats.clock(lv.seconds),
                              fill=self.DIM, font=self.f_small)
            dx = c.bbox(t)[2] + 9
            for d in range(lv.deaths):   # a red dot per death
                c.create_oval(dx - 3, y - 3, dx + 3, y + 3, fill=self.RED, width=0)
                dx += 9
            y += row

        # legend, wrapping if the labels don't fit on one line
        ly, lx = y - row / 2 + 14, x0
        for draw, label in ((lambda x, y: c.create_rectangle(x, y - 4, x + 12, y + 4, fill=self.DONE, width=0), "beaten"),
                            (lambda x, y: c.create_oval(x + 3, y - 3, x + 9, y + 3, fill=self.RED, width=0), "death"),
                            (lambda x, y: self.glyph(x + 6, y, "letter", "S"), "Skedar letter"),
                            (lambda x, y: self.glyph(x + 6, y, "clearance"), "clearance"),
                            (lambda x, y: self.glyph(x + 6, y, "item"), "item"),
                            (lambda x, y: self.glyph(x + 6, y, "armor"), "shield")):
            w = 17 + self.f_small.measure(label)
            if lx > x0 and lx + w > x1:
                lx, ly = x0, ly + small_h + 8
            draw(lx, ly)
            c.create_text(lx + 17, ly, anchor="w", text=label, fill=self.DIM, font=self.f_small)
            lx += w + 18
        c.configure(height=ly + small_h + 8)

        # the names of what's under the pointer
        self.tip_bg = c.create_rectangle(0, 0, 0, 0, fill=self.INK, width=0, state="hidden")
        self.tip = c.create_text(0, 0, anchor="sw", text="", fill="#ffffff", font=self.f_small, state="hidden")
        if master is not None and master.winfo_viewable():
            self.transient(master)
            self.geometry(f"+{master.winfo_rootx() + 60}+{master.winfo_rooty() + 30}")

    def pickups(self, lv, bx0, bw, y):
        """Draw a level's pickups along its bar; returns the right edge of the last one."""
        c, right = self.c, bx0
        clusters = []          # runs of pickups each within STEP pixels of the one before
        for t, num, how in sorted(lv.items):
            x = bx0 + bw * min(t / lv.seconds, 1.0) if lv.seconds else bx0
            if clusters and x - clusters[-1][-1][0] <= self.STEP:
                clusters[-1].append((x, t, num, how))
            else:
                clusters.append([(x, t, num, how)])
        for cluster in clusters:
            groups = {}        # one icon per kind (per letter), in the order they were found
            for x, t, num, how in cluster:
                kind, name = self.kind_of(num, how)
                letter = name.strip()[-1:].upper() if kind == "letter" else ""
                groups.setdefault((kind, letter), []).append((t, name))
            gx = max(cluster[0][0], right + 9 if right > bx0 else bx0)
            for (kind, letter), found in groups.items():
                ids = self.glyph(gx, y, kind, letter)
                right = gx + 7
                if len(found) > 1:
                    n = c.create_text(gx + 9, y, anchor="w", text=f"×{len(found)}", fill=self.INK, font=self.f_small_bold)
                    ids.append(n)
                    right = c.bbox(n)[2]
                tip = "\n".join(f"{runstats.clock(t)}  {name}" for t, name in found)
                for i in ids:
                    c.tag_bind(i, "<Enter>", lambda e, s=tip, x=gx, y=y: self.show_tip(s, x, y))
                    c.tag_bind(i, "<Leave>", lambda e: self.hide_tip())
                gx = right + 10
        return right

    def kind_of(self, num, how):
        kind, name = self.items.get(num, (None, ""))
        if how == "armor":
            return "armor", "Shield"
        if kind in ("letter", "clearance", "armor"):
            return kind, name
        return "item", name

    def glyph(self, x, y, kind, letter=""):
        c = self.c
        if kind == "letter":
            ids = [c.create_oval(x - 7, y - 7, x + 7, y + 7, fill=self.GOLD, outline=self.BG, width=1),
                   c.create_text(x, y, text=letter, fill="#ffffff", font=self.f_glyph)]
        elif kind == "clearance":
            ids = [c.create_rectangle(x - 5, y - 6, x + 5, y + 6, fill=self.CLEAR, outline=self.BG, width=1),
                   c.create_line(x - 2, y - 2, x + 3, y - 2, fill="#ffffff"),
                   c.create_line(x - 2, y + 1, x + 3, y + 1, fill="#ffffff")]
        elif kind == "armor":
            ids = [c.create_polygon(x - 5, y - 6, x + 5, y - 6, x + 5, y, x, y + 7, x - 5, y,
                                    fill=self.ARMOR, outline=self.BG, width=1)]
        else:
            ids = [c.create_polygon(x, y - 6, x + 6, y, x, y + 6, x - 6, y, fill=self.ITEM, outline=self.BG, width=1)]
        return ids

    def show_tip(self, text, x, y):
        c = self.c
        c.itemconfigure(self.tip, text=text, state="normal")
        c.coords(self.tip, x + 10, y - 10)
        bx0, by0, bx1, by1 = c.bbox(self.tip)
        if bx1 > self.W - 8:   # keep it inside the window
            c.move(self.tip, self.W - 8 - bx1, 0)
        if by0 < 6:            # no room above: show it under the icon
            c.move(self.tip, 0, (y + 12) - by0)
        bx0, by0, bx1, by1 = c.bbox(self.tip)
        c.coords(self.tip_bg, bx0 - 5, by0 - 2, bx1 + 5, by1 + 2)
        c.itemconfigure(self.tip_bg, state="normal")
        c.tag_raise(self.tip_bg)
        c.tag_raise(self.tip)

    def hide_tip(self):
        self.c.itemconfigure(self.tip, state="hidden")
        self.c.itemconfigure(self.tip_bg, state="hidden")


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
        self.keep_ammo = tk.BooleanVar(value=False)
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
        cur.columnconfigure(4, weight=1)
        ttk.Label(cur, textvariable=self.status, justify="left", wraplength=WRAP).grid(
            row=0, column=0, columnspan=6, sticky="w", padx=8, pady=(2, 4))
        ttk.Button(cur, text="Copy race code", command=self.copy_code).grid(row=1, column=0, sticky="w", padx=(8, 4), pady=(0, 6))
        ttk.Button(cur, text="Spoiler log...", command=self.open_spoiler).grid(row=1, column=1, sticky="w", padx=(0, 4), pady=(0, 6))
        ttk.Button(cur, text="Save Seed as ROM", command=self.make_n64_rom).grid(row=1, column=2, sticky="w", padx=(0, 4), pady=(0, 6))
        ttk.Button(cur, text="N64 Controller Settings...", command=self.open_n64_settings).grid(
            row=1, column=3, sticky="w", padx=(0, 4), pady=(0, 6))
        ttk.Button(cur, text="Stats", command=self.open_stats).grid(row=1, column=4, sticky="w", pady=(0, 6))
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
        ttk.Checkbutton(box, text="Shields respawn when you re-enter a level", variable=self.armor_respawn).grid(
            row=0, column=0, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Restart a level with the ammo you entered with", variable=self.keep_ammo).grid(
            row=1, column=0, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Use JP shields", variable=self.jp_armor).grid(row=2, column=0, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Use JP auto-aim", variable=self.jp_autoaim).grid(
            row=3, column=0, sticky="w", padx=8, pady=(0, 4))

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
        ttk.Checkbutton(box, text="Keys and gadgets glow gold until you pick them up (PC only)", variable=self.glow_items).grid(
            row=0, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Checkbutton(box, text="Announce carried items when a level starts", variable=self.handover).grid(
            row=1, column=0, columnspan=3, sticky="w", padx=8)
        ttk.Label(box, text="Guards carrying an item (PC only)").grid(row=2, column=0, sticky="w", padx=8, pady=(0, 4))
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
        self.update_text = tk.StringVar(value=self.version_text())
        self.update_label = ttk.Label(row, textvariable=self.update_text, foreground=NOTE)
        self.update_label.grid(row=0, column=0, padx=(0, 6))
        self.update_label.bind("<Control-Button-1>", self.toggle_test_updates)
        style = ttk.Style(self)
        style.configure("Update.TButton", foreground=ALERT)
        style.map("Update.TButton", foreground=[("!disabled", ALERT)])
        self.update_button = ttk.Button(row, text="Check for updates", command=self.check_updates)
        self.update_button.grid(row=0, column=1)
        report = ttk.Frame(self)
        report.grid(row=5, column=0, sticky="w", padx=8, pady=(0, 6))
        ttk.Button(report, text="Report a bug", command=self.report_bug).grid(row=0, column=0, padx=(0, 6))
        self.report_text = tk.StringVar()
        ttk.Label(report, textvariable=self.report_text, foreground=NOTE).grid(row=0, column=1)
        self.update_release = None
        self.update_busy = False
        self.check_updates(quiet=True)
        self.watch_game()

    def report_bug(self):
        """One file with the version, seed, settings, run log and any crash,
        copied to the clipboard."""
        log = None
        seed_path = self.rando / "seed.bin"
        try:
            flags, lo, hi = struct.unpack_from("<III", seed_path.read_bytes(), 8)
            log = self.rando / f"log-{hi:08x}{lo:08x}-{flags:x}.txt"
        except (OSError, struct.error):   # no seed, or a damaged one
            pass
        try:
            path = bugreport.write(self.root / bugreport.FOLDER, APP_TITLE, self.status.get(), log, self.root / "pd.crash.log")
        except OSError as e:
            messagebox.showerror(APP_TITLE, f"The bug report couldn't be saved: {e}")
            return
        if os.name == "nt":
            copied = bugreport.copy_file(path)
        else:
            self.clipboard_clear()
            self.clipboard_append(path.read_text(encoding="utf-8"))
            copied = True
        self.report_text.set(f'{"Copied and saved" if copied else "Saved"} in "{bugreport.FOLDER}"')

    def version_text(self):
        return f"Version {RELEASE}" + (" (test updates)" if updater.test_updates(self.rando) else "")

    def toggle_test_updates(self, _event=None):
        """Hidden: Ctrl+click on the version offers this copy pre-releases too."""
        if self.update_busy:
            return
        updater.test_updates(self.rando, not updater.test_updates(self.rando))
        self.update_release = None
        self.update_label.configure(foreground=NOTE)
        self.update_button.configure(text="Check for updates", style="TButton")
        self.check_updates()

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
        if getattr(self, "_game_was_running", False) and not busy and not self._finished_before_play:
            run = self.run_stats()
            if run and run[0].finished_at is not None:   # this session ended the run
                self._finished_before_play = True
                self.open_stats()
        self._game_was_running = busy
        self.after(1000, self.watch_game)

    def run_stats(self):
        """(RunStats, items found, items total, race code, item names) for the current seed, or None."""
        code, _ = self.current()
        seed_path = self.rando / "seed.bin"
        if not code or not seed_path.exists():
            return None
        blob = seed_path.read_bytes()
        flags, lo, hi = struct.unpack_from("<III", blob, 8)
        log = self.rando / f"log-{hi:08x}{lo:08x}-{flags:x}.txt"
        if not log.exists():
            return None
        run = runstats.parse(log.read_text(encoding="utf-8", errors="replace"))
        prog = read_progress(self.rando)
        found, total = (prog[2], prog[3]) if prog else (run.found, 0)
        return run, found, total, code, seed_items(blob)

    def open_stats(self):
        data = self.run_stats()
        if data is None:
            messagebox.showinfo(APP_TITLE, "No stats yet: play this seed first.")
            return
        StatsWindow(self, *data)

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
        test = updater.test_updates(self.rando)
        if updater.is_newer(self.update_release, test):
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
                self.update_text.set(self.version_text() if quiet else
                                     f"{self.version_text()}: couldn't reach GitHub to check")
            elif rel is not None and rel.forced and getattr(sys, "frozen", False) and not self.game_running():
                self.update_release = rel   # this version was withdrawn: no click needed
                self.get_update()
            elif updater.is_newer(rel, test):
                self.update_release = rel
                self.update_text.set(f"New {'test version' if rel.test else 'update'} available: {rel.tag}")
                self.update_label.configure(foreground=ALERT)
                self.update_button.configure(text=f"Get {rel.tag}", style="Update.TButton")
                if os.environ.get("PD_RANDO_UPDATE_AUTOCLICK"):   # testing: updater.py PD_RANDO_UPDATE_FEED
                    self.get_update()
            else:
                self.update_text.set(self.version_text() if quiet else f"{self.version_text()}: up to date")

        self.run_in_background(lambda: updater.latest(test=test), done)

    def get_update(self):
        """One click: download with a progress bar, then the new version
        replaces this one in the same folder and opens."""
        rel = self.update_release
        if not getattr(sys, "frozen", False):
            webbrowser.open(rel.page)   # running from the source code: nothing to replace
            return
        if self.game_running():
            return   # the button is greyed out while the game runs (watch_game)
        back = rel.number < updater.CURRENT
        bar = ProgressWindow(self, f"{'Going back' if back else 'Updating'} to {rel.tag}")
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
                            jp_autoaim=self.jp_autoaim.get(), ammo_crates=self.ammo_crates.get(), keep_ammo=self.keep_ammo.get())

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

    def make_n64_rom(self):
        """The current seed as an N64 ROM (flash cart or emulator): the base ROM
        from randomizer/n64/build_base.sh plus this seed."""
        code, _ = self.current()
        if not code:
            messagebox.showinfo(APP_TITLE, "Generate a seed or load a race code first.")
            return
        try:
            seed, settings = gen.parse_race_code(code)
        except (ValueError, IndexError):
            messagebox.showerror(APP_TITLE, "The current seed was made by a different randomizer version.")
            return
        prefs = self.load_prefs()
        base, old = None, ""
        for p in (n64rom.find_base(self.root), n64rom.find_base(self.root.parent), prefs.get("n64_base")):
            if base is None and p and Path(p).exists():
                bad = n64rom.check_base(Path(p).read_bytes())
                if bad is None:
                    base = Path(p)
                else:
                    old = f"{p} can't be used: {bad}.\n\n"
        if base is None:
            if not messagebox.askokcancel(
                    APP_TITLE, f"{old}Pick the N64 base ROM ({n64rom.BASE_NAME}).\n\nIt's built from your own Perfect "
                               "Dark ROM with randomizer/n64/build_base.sh (Linux or WSL), see the README."):
                return
            picked = filedialog.askopenfilename(title="N64 base ROM", filetypes=[("N64 ROM", "*.z64")])
            if not picked:
                return
            base = Path(picked)
        out = filedialog.asksaveasfilename(title="Save the N64 ROM", defaultextension=".z64",
                                           initialfile=f"perfectdark-rando-{code}.z64",
                                           filetypes=[("N64 ROM", "*.z64")])
        if not out:
            return
        emulator = prefs.get("n64_for") == "emulator"
        self.config(cursor="watch")
        self.update()
        try:
            if Path(out).exists() and Path(out).samefile(base):
                raise ValueError("that would overwrite the base ROM, pick another name")
            rom = n64rom.patch(base.read_bytes(), gen.seed_bytes(gen.generate(seed, settings)),
                               settings=n64rom.saved_settings(prefs), timer=self.show_timer.get(), emulator=emulator)
            Path(out).write_bytes(rom)
        except (gen.GenerationError, ValueError, OSError) as e:
            messagebox.showerror(APP_TITLE, f"Could not make the N64 ROM: {e}")
            return
        finally:
            self.config(cursor="")
        self.save_prefs(n64_base=str(base))
        messagebox.showinfo(APP_TITLE, f"Saved {out}\n\nIt needs an "
                                       "Expansion Pak, and the save type set to EEPROM 16K. Items don't glow, "
                                       "guards aren't greyer and levels aren't mirrored on the N64.")

    def open_n64_settings(self):
        """The options a new agent starts with on the N64 (rando.c randoDefaultSettings)."""
        prefs = self.load_prefs()
        cur = {**n64rom.N64_DEFAULTS, **n64rom.saved_settings(prefs)}
        win = tk.Toplevel(self)
        win.title("N64 Controller Settings")
        win.resizable(False, False)
        win.transient(self)
        frame = ttk.Frame(win, padding=10)
        frame.grid(row=0, column=0, sticky="nsew")
        v = {k: tk.BooleanVar(value=x) if isinstance(x, bool) else tk.StringVar(value=x)
             for k, x in cur.items() if k in n64rom.N64_DEFAULTS}
        made_for = tk.StringVar(value=prefs.get("n64_for", "cart"))
        row = 0

        def radios(text, var, options):
            nonlocal row
            ttk.Label(frame, text=text).grid(row=row, column=0, sticky="w", padx=(0, 10), pady=3)
            box = ttk.Frame(frame)
            box.grid(row=row, column=1, sticky="w")
            for i, (name, value) in enumerate(options):
                ttk.Radiobutton(box, text=name, variable=var, value=value).pack(side="left", padx=(8 if i else 0, 0))
            row += 1

        for key, name, values in (("control", "Control style", n64rom.CONTROL_STYLES), ("screen", "Screen", n64rom.SCREENS)):
            ttk.Label(frame, text=name).grid(row=row, column=0, sticky="w", padx=(0, 10), pady=3)
            ttk.Combobox(frame, textvariable=v[key], values=values, state="readonly", width=16).grid(row=row, column=1, sticky="w")
            row += 1
        radios("Ratio", v["ratio_16_9"], [("Normal", False), ("16:9", True)])
        radios("Resolution", v["hires"], [("Normal", False), ("Hi-res", True)])
        radios("Aim control", v["aim_toggle"], [("Hold", False), ("Toggle", True)])
        box = ttk.Frame(frame)
        box.grid(row=row, column=0, columnspan=2, sticky="w", pady=(4, 0))
        row += 1
        for i, (key, name) in enumerate((
                ("auto_aim", "Auto-aim"), ("sight", "Sight on screen"), ("ammo", "Ammo on screen"),
                ("look_ahead", "Look ahead"), ("head_roll", "Head roll"), ("gun_function", "Show gun function"),
                ("show_target", "Always show target"), ("zoom_range", "Show zoom range"),
                ("look_reverse", "Reverse pitch"))):
            ttk.Checkbutton(box, text=name, variable=v[key]).grid(row=i // 2, column=i % 2, sticky="w", padx=(0, 14), pady=1)
        radios("ROM for", made_for, [("Flash cart", "cart"), ("Emulator", "emulator")])
        ttk.Label(frame, text="Every new agent starts with these.\nApplies to the next ROM you make with Save Seed as ROM.",
                  foreground=NOTE, justify="left").grid(row=row, column=0, columnspan=2, sticky="w", pady=(8, 4))
        row += 1

        def reset():
            for key, var in v.items():
                var.set(n64rom.N64_DEFAULTS[key])
            made_for.set("cart")

        def save():
            self.save_prefs(n64_settings={key: var.get() for key, var in v.items()}, n64_settings_v=2, n64_for=made_for.get())
            win.destroy()

        buttons = ttk.Frame(frame)
        buttons.grid(row=row, column=0, columnspan=2, sticky="ew", pady=(6, 0))
        ttk.Button(buttons, text="Reset", command=reset).pack(side="left")
        ttk.Button(buttons, text="Cancel", command=win.destroy).pack(side="right")
        ttk.Button(buttons, text="Save", command=save).pack(side="right", padx=(0, 6))
        win.grab_set()
        return win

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
        run = self.run_stats()
        self._finished_before_play = bool(run and run[0].finished_at is not None)
        env = dict(os.environ, PD_RANDO_TIMER="1" if self.show_timer.get() else "0")
        self.game = subprocess.Popen([str(exe), "--portable"], cwd=str(self.root), env=env)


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

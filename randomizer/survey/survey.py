"""PD original-item survey v3: props + intro + AI scripts (US ntsc-final, solo, player 1).

Usage: python -I pd_survey2.py <repo> [setup-suffix-to-list]
"""
import re, sys
from collections import defaultdict

import os
# run as a script: <repo> [setup]; imported (locks.py): this repo
_ARGV = sys.argv if __name__ == "__main__" or (len(sys.argv) > 1 and os.path.isdir(sys.argv[1])) else [sys.argv[0]]
ROOT = _ARGV[1] if len(_ARGV) > 1 else os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIST = _ARGV[2] if len(_ARGV) > 2 else None
LEVELS = [
    ("Defection", "ame"), ("Investigation", "ear"), ("Extraction", "ark"),
    ("Villa", "eld"), ("Chicago", "pete"), ("G5 Building", "depo"),
    ("Infiltration", "lue"), ("Rescue", "lip"), ("Escape", "tra"),
    ("Air Base", "cave"), ("Air Force One", "rit"), ("Crash Site", "azt"),
    ("Pelagic II", "dam"), ("Deep Sea", "pam"), ("Defense", "imp"),
    ("Attack Ship", "lee"), ("Skedar Ruins", "sho"),
    ("Mr. Blonde's Revenge", "wax"), ("Maian SOS", "sev"), ("WAR!", "stat"),
]
DIFFS = ["A", "SA", "PA"]
DIFFIDX = {"DIFF_A": 0, "DIFF_SA": 1, "DIFF_PA": 2, "DIFF_PD": 3}
EXCL = {"A": "OBJFLAG2_EXCLUDE_A", "SA": "OBJFLAG2_EXCLUDE_SA", "PA": "OBJFLAG2_EXCLUDE_PA"}
VERS = ["NTSC_BETA", "NTSC_1_0", "NTSC_FINAL", "PAL_BETA", "PAL_FINAL", "JPN_FINAL"]
PICKUPS = ("weapon", "key", "shield", "ammocrate", "ammocratemulti")
PLAYER = {"CHR_BOND", "CHR_P1P2"}
COOPCHRS = {"CHR_COOP", "CHR_ANTI"}
# Not pickups: Skedar Ruins altar display copies (shown after a sacrifice)
EXCLUDE = {("sho", t) for t in range(0x47, 0x4c)}
KEEP_DESPITE_DISABLE = {("depo", 0x3e), ("cave", 0x2b), ("lip", 0x00)}  # crossbow handed to a cloaked guard; mine that blows if shot; the one lab coat
EXTRA_OBJECTIVE = {("depo", 0x0c)}  # G5 backup disk (collectable stdobject, objective via flags)
# Guns a character only carries, and the R-Tracker shows as special: pickups like any other.
# (Infiltration's rocket launcher: its guard lies dead in the minefield when you get there.)
CARRIED = {("lue", 0x53)}
SKIPW = {"NONE", "NOAMMO", "AICANNOTUSE", "UNARMED"}


def vcond(expr):
    e = re.sub(r"VERSION_(\w+)", lambda m: str(VERS.index(m.group(1))), expr)
    e = e.replace("VERSION", str(VERS.index("NTSC_FINAL"))).replace("&&", " and ").replace("||", " or ")
    e = e.replace("defined(PLATFORM_N64)", "0").replace("!", " not ")
    return bool(eval(e))


def preprocess(text):
    # block comments (one in Investigation's object list) would read as commands
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    def cond(expr):
        try:
            return vcond(expr.split("//")[0])
        except Exception:
            return True

    # stack entries: [this branch active, some branch of this #if already taken]
    out, stack = [], []
    for line in text.splitlines():
        st = line.strip()
        if st.startswith("#if "):
            c = cond(st[4:])
            stack.append([c, c]); continue
        if st.startswith("#ifdef") or st.startswith("#ifndef"):
            c = st.startswith("#ifndef")
            stack.append([c, c]); continue
        if st.startswith("#elif"):
            c = not stack[-1][1] and cond(st[5:])
            stack[-1] = [c, stack[-1][1] or c]; continue
        if st.startswith("#else"):
            stack[-1] = [not stack[-1][1], True]; continue
        if st.startswith("#endif"):
            stack.pop(); continue
        if all(e[0] for e in stack):
            out.append(line)
    return out


def args(st):
    inner = st[st.index("(") + 1: st.rindex(")")]
    return [a.strip() for a in inner.split(",")]


def survey(s):
    lines = preprocess(open(f"{ROOT}/src/setups/setup{s}.c", encoding="latin1").read())
    defs = {}
    for l in lines:
        m = re.match(r"\s*#define\s+(OBJ_\w+|CHR_\w+)\s+(0x[0-9a-fA-F]+|\d+)", l)
        if m:
            defs[m.group(1)] = int(m.group(2), 0)
    # --- props ---
    objs, bytag = [], {}
    inprops, intro = False, []
    inintro = False
    cmds, buf = [], ""
    for l in lines:
        st = l.strip().split("//")[0].strip()
        if st.startswith("u32 props[]"):
            inprops = True; continue
        if st.startswith("s32 intro[]"):
            inintro = True; continue
        if inintro:
            if st.startswith("intro_weapon("):
                intro.append(args(st)[0].replace("WEAPON_", ""))
            if st.startswith("endintro") or st.startswith("};"):
                inintro = False
            continue
        if not inprops or not st:
            continue
        if st.startswith("endprops") or st == "};":
            inprops = False; continue
        buf = (buf + " " + st).strip()
        if buf.count("(") > buf.count(")"):
            continue
        cmds.append(buf); buf = ""
    tags, links = [], []
    for i, st in enumerate(cmds):
        m = re.match(r"tag\((\w+),\s*(-?\d+)\)", st)
        if m:
            tags.append((defs.get(m.group(1)) if m.group(1) in defs else int(m.group(1), 0), i + int(m.group(2))))
        m = re.match(r"link_guns\((-?\d+),\s*(-?\d+)\)", st)
        if m:
            links.append(i + int(m.group(1)))
    renames = {}
    for i, st in enumerate(cmds):
        m = re.match(r"rename_object\((-?\d+),\s*WEAPON_(\w+)", st)
        if m:
            renames[i + int(m.group(1))] = m.group(2)
    tagof = {}
    for t_, idx in tags:
        tagof.setdefault(idx, t_)
    # which difficulties each character spawns on (SPAWNFLAG_ONLYONA/SA/PA)
    chrdiffs = {}
    for st in cmds:
        if st.startswith("chr("):
            ca = args(st)
            try:
                num = defs[ca[1]] if ca[1] in defs else int(ca[1], 0)
            except ValueError:
                continue
            only = {d for d, f in (("A", "SPAWNFLAG_ONLYONA"), ("SA", "SPAWNFLAG_ONLYONSA"),
                                   ("PA", "SPAWNFLAG_ONLYONPA")) if f in ca[0]}
            chrdiffs[num] = only or set(DIFFS)
    blue = {defs[t] if t in defs else int(t, 0)
            for t in re.findall(r"set_object_flag3\((\w+),\s*OBJFLAG3_RTRACKED_BLUE", " ".join(lines))}
    objtags = set()
    for st in cmds:
        m = re.match(r"require_object_collected\((\w+)\)", st)
        if m:
            objtags.add(defs[m.group(1)] if m.group(1) in defs else int(m.group(1), 0))
    for i, st in enumerate(cmds):
        kind = st.split("(")[0].strip()
        if not re.match(r"^\w+$", kind) or "(" not in st or kind in (
                "tag", "link_guns", "briefing", "beginobjective", "endobjective", "complete_flags",
                "fail_flags", "require_object_collected", "rename_object", "require_object_destroyed",
                "require_object_thrown", "require_object_holographed", "require_room_entered",
                "require_object_thrown_in_room", "safeitem", "padlocked_door", "lift_door", "camera2"):
            continue
        a = args(st)
        o = {"kind": kind, "tag": tagof.get(i), "a": a, "line": st, "linked": i in links, "idx": i,
             "rename": renames.get(i)}
        o["carried"] = (s, o["tag"]) in CARRIED or (o["tag"] in blue and "OBJFLAG_WEAPON_AICANNOTUSE" in st)
        o["objective"] = o["tag"] in objtags or (s, o["tag"]) in EXTRA_OBJECTIVE
        if kind in PICKUPS or o["objective"]:
            o["pickup"] = True
            o["diffs"] = {d for d in DIFFS if EXCL[d] not in a[4]} if len(a) > 4 else set(DIFFS)
            o["guard"] = "OBJFLAG_ASSIGNEDTOCHR" in a[3] if len(a) > 3 else False
            if o["guard"]:
                # carried by a character: only where that character exists
                try:
                    carrier = defs[a[2]] if a[2] in defs else int(a[2], 0)
                except ValueError:
                    carrier = None
                if carrier in chrdiffs:
                    o["diffs"] &= chrdiffs[carrier]
            o["inside"] = "OBJFLAG_INSIDEANOTHEROBJ" in st
            o["pad"] = a[2] if len(a) > 2 else "?"
            w = [o["rename"]] if o["rename"] else re.findall(r"WEAPON_(\w+)", st)
            o["item"] = (w[-1] if w else {"key": "KEY " + a[1].replace("MODEL_", ""), "shield": "BODY ARMOR",
                         "ammocrate": "AMMO CRATE", "ammocratemulti": "AMMO CRATE"}.get(kind, a[1].replace("MODEL_", "")))
            o["start"], o["coop"], o["given"], o["disabled"], o["moved"] = set(), False, [], set(), False
        objs.append(o)
        if o["tag"] is not None:
            bytag.setdefault(o["tag"], o)
    # --- scripts ---
    def resolve(tok):
        tok = tok.strip()
        if tok in defs:
            return defs[tok]
        try:
            return int(tok, 0)
        except ValueError:
            return None
    func, cond = None, []  # cond: list of (label, allowed diff set)
    funcs_with_give = []
    pending_else = None
    for l in lines:
        st = l.strip().split("//")[0].strip()
        m = re.match(r"u8 (func\w+)\[\]", st)
        if m:
            func, cond, pending_else, terminated = m.group(1), [], None, False; continue
        if not func:
            continue
        if st.startswith("};"):
            func = None; continue
        if not st:
            continue
        allowed = set(DIFFS)
        for _, ds in cond:
            allowed &= ds
        m = re.match(r"label\((0x[0-9a-fA-F]+)\)", st)
        if m:
            lab = int(m.group(1), 16)
            for i in range(len(cond) - 1, -1, -1):
                if cond[i][0] == lab:
                    lbl, ds = cond.pop(i)
                    if pending_else and pending_else[1] == i:
                        cond.append((pending_else[0], set(DIFFS) - ds))
                    elif terminated:
                        cond.append((-1, set(DIFFS) - ds))  # rest of function: only the jumpers
                    break
            pending_else = None
            terminated = False
            continue
        m = re.match(r"goto_next\((0x[0-9a-fA-F]+)\)", st)
        if m and cond:
            pending_else = (int(m.group(1), 16), len(cond) - 1)
            continue
        terminated = bool(re.match(r"(set_ailist\(CHR_SELF|endlist|goto_first)", st)) and bool(cond)
        m = re.match(r"if_difficulty_(lt|gt)\((DIFF_\w+),\s*(?:/\*goto\*/\s*)?(0x[0-9a-fA-F]+)\)", st)
        if m:
            op, d, lab = m.group(1), DIFFIDX[m.group(2)], int(m.group(3), 16)
            if op == "lt":
                ds = {x for i, x in enumerate(DIFFS) if i >= d}
            else:
                ds = {x for i, x in enumerate(DIFFS) if i <= d}
            cond.append((lab, ds))
            continue
        m = re.match(r"give_keycard_if_alive\((\w+)\)", st)
        if m:
            o = bytag.get(defs.get("OBJ_KEYCARD"))
            if o and o.get("pickup"):
                o["given"].append((m.group(1), func, frozenset(allowed)))
            continue
        m = re.match(r"(give_object_to_chr|disable_object|destroy_object|move_object_to_pad)\((.*)\)", st)
        if m:
            a = [x.strip() for x in m.group(2).split(",")]
            o = bytag.get(resolve(a[0]))
            if not o:
                continue
            if not o.get("pickup"):
                if m.group(1) != "give_object_to_chr":
                    continue
                aa = o["a"]
                o.update(pickup=True, diffs={d for d in DIFFS if len(aa) > 4 and EXCL[d] not in aa[4]} or set(DIFFS),
                         guard=False, inside=False, pad=aa[2] if len(aa) > 2 else "?",
                         item=o["rename"] or (re.findall(r"WEAPON_(\w+)", o["line"]) or [aa[1].replace("MODEL_", "")])[-1],
                         start=set(), coop=False, given=[], disabled=set(), moved=False)
            if m.group(1) == "give_object_to_chr":
                chr_ = a[1]
                if chr_ in PLAYER:
                    o["given"].append((chr_, func, frozenset(allowed)))
                elif chr_ in COOPCHRS:
                    o["coop"] = True
                else:
                    o["given"].append((chr_, func, frozenset(allowed)))
            elif m.group(1) == "move_object_to_pad":
                o["moved"] = True
            else:
                o["disabled"] |= allowed
                o.setdefault("disabledby", set()).add(func + ":" + "/".join(d for d in DIFFS if d in allowed))
    return objs, intro


def classify(o):
    """Return per-difficulty category or None."""
    res = {}
    if (CUR, o["tag"]) in EXCLUDE:
        return res
    for d in DIFFS:
        if d not in o["diffs"]:
            continue
        if o.get("linked"):
            continue
        if o["item"] in SKIPW:
            continue
        cat = None
        playergives = [g for g in o["given"] if g[0] in PLAYER and d in g[2]]
        guardgives = [g for g in o["given"] if g[0] not in PLAYER and d in g[2]]
        if playergives:
            f = playergives[0][1]
            cat = "start"
        elif o["coop"] and not o["given"]:
            cat = None
        elif [g for g in guardgives if g[0] in ("CHR_TARGET", "CHR_PRESET")]:
            cat = "handover (ally)"
        elif guardgives:
            cat = "guard (script)"
        elif o["guard"]:
            cat = "guard"
        elif o["objective"] and o["kind"] not in PICKUPS:
            cat = "objective object"
        elif o["inside"]:
            cat = "inside object"
        elif o["pad"] == "-1":
            cat = "UNPLACED?"
        else:
            cat = "level"
        if cat and o["kind"] in ("weapon",) and o["guard"] and not playergives \
                and not guardgives and not o["objective"] and not o["carried"]:
            # ordinary guard guns: only count gadgets/keys carried by guards
            if not re.match(r"(KEYCARD|NECKLACE|DATAUPLINK|SUITCASE|DISGUISE|BACKUPDISK|RESEARCHTAPE|FLIGHTPLANS|"
                            r"BRIEFCASE|AUTOSURGEON|DOORDECODER|SKEDARBOMB|EXPLOSIVES|TRACERBUG|COMMSRIDER|"
                            r"TARGETAMPLIFIER|HORIZONSCANNER|PSYCHOSISGUN|EYESPY|NIGHTVISION|XRAYSCANNER|IRSCANNER|"
                            r"CLOAKINGDEVICE|RTRACKER|PRESIDENTSCANNER|MINISKEDAR|SHIELDTECHITEM|"
                            r"ECMMINE|TESTER|DY357LX)", o["item"]):
                cat = None
        if cat and d in o["disabled"] and cat != "start":
            if (CUR, o["tag"]) in KEEP_DESPITE_DISABLE:
                pass
            else:
                cat = None  # removed by a level-start script on this difficulty (or a scripted effect object)
        if cat:
            res[d] = cat
    return res


summary = []
for name, s in ([] if LIST == "--export" else LEVELS):
    CUR = s
    objs, intro = survey(s)
    counts = {d: defaultdict(int) for d in DIFFS}
    listing = []
    for o in objs:
        if not o.get("pickup"):
            continue
        cl = classify(o)
        for d, cat in cl.items():
            counts[d]["ammo crate" if o["item"] == "AMMO CRATE" else cat] += 1
        if cl and LIST == s:
            cats = sorted(set(cl.values()))
            for c in cats:
                ds = "/".join(d for d in DIFFS if cl.get(d) == c)
                listing.append(f"  {o['item']:22} {c:40} {ds}   tag={o['tag']}" + (f"   by {sorted(o['disabledby'])}" if 'disabled' in c else ""))
    for d in DIFFS:
        counts[d]["start (intro)"] += len([w for w in intro if w not in SKIPW])
    summary.append((name, counts, intro))
    if LIST == s:
        print(name, "intro weapons:", intro)
        print("\n".join(listing))

if LIST is None:
    keys = ["level", "inside object", "objective object", "guard", "guard (script)", "handover (ally)", "start", "start (intro)", "ammo crate", "UNPLACED?"]
    print("level".ljust(21) + "".join(k[:13].rjust(14) for k in keys))
    for name, c, _ in summary:
        row = name.ljust(21)
        for k in keys:
            vals = [sum(v for kk, v in c[d].items() if (k == "DISABLED" and "[disabled" in kk) or (k != "DISABLED" and kk.split(" [")[0] == k)) for d in DIFFS]
            row += ("/".join(map(str, vals)) if len(set(vals)) > 1 else str(vals[0])).rjust(14)
        print(row)

if LIST is None:
    SP = ["level", "inside object", "objective object", "guard", "guard (script)", "handover (ally)"]
    print()
    tot = [0, 0, 0]; tst = [0, 0, 0]
    for name, c, intro in summary:
        sp = [sum(v for k, v in c[d].items() if k in SP) for d in DIFFS]
        stt = [c[d]["start"] + c[d]["start (intro)"] for d in DIFFS]
        tot = [a + b for a, b in zip(tot, sp)]; tst = [a + b for a, b in zip(tst, stt)]
        print(f"{name:21} spots {'/'.join(map(str, sp)):10} start {'/'.join(map(str, stt))}")
    print(f"{'TOTAL':21} spots {'/'.join(map(str, tot)):10} start {'/'.join(map(str, tst))}")


def export(path):
    """World file: every classified object per level, per difficulty."""
    import json
    world = {}
    for name, s in LEVELS:
        global CUR
        CUR = s
        objs, intro = survey(s)
        rows = []
        for o in objs:
            if not o.get("pickup"):
                continue
            cl = classify(o)
            if cl:
                rows.append({"idx": o["idx"], "tag": o["tag"], "kind": o["kind"], "item": o["item"],
                             "cat": cl, "args": o["a"]})
        world[s] = {"name": name, "intro": [w for w in intro if w not in SKIPW], "objects": rows}
    with open(path, "w", encoding="utf-8") as f:
        json.dump(world, f, indent=1)
    return world

if LIST == "--export":
    export(sys.argv[3])

"""List each solo level's objectives and every script check on the player's items.

Usage: python -I needs.py <repo> [setup-suffix ...]
"""
import re, sys

ROOT = sys.argv[1]
LEVELS = sys.argv[2:] or "ame ear ark eld pete depo lue lip tra cave rit azt dam pam imp lee sho wax sev stat".split()
VERS = ["NTSC_BETA", "NTSC_1_0", "NTSC_FINAL", "PAL_BETA", "PAL_FINAL", "JPN_FINAL"]
PLAYERS = ("CHR_BOND", "CHR_P1P2", "CHR_PLAYER", "CHR_TARGET")


def vcond(expr):
    e = re.sub(r"VERSION_(\w+)", lambda m: str(VERS.index(m.group(1))), expr)
    e = e.replace("VERSION", str(VERS.index("NTSC_FINAL"))).replace("&&", " and ").replace("||", " or ")
    return bool(eval(e))


def preprocess(text):
    out, stack = [], []
    for line in text.splitlines():
        st = line.strip()
        if st.startswith("#if "):
            try:
                stack.append(vcond(st[4:].split("//")[0]))
            except Exception:
                stack.append(True)
            continue
        if st.startswith(("#ifdef", "#ifndef")):
            stack.append(st.startswith("#ifndef")); continue
        if st.startswith("#else"):
            stack[-1] = not stack[-1]; continue
        if st.startswith("#endif"):
            stack.pop(); continue
        if all(stack):
            out.append(line)
    return out


for s in LEVELS:
    lines = preprocess(open(f"{ROOT}/src/setups/setup{s}.c", encoding="latin1").read())
    defs = {}
    for l in lines:
        m = re.match(r"\s*#define\s+(\w+)\s+(0x[0-9a-fA-F]+|\d+)\b", l)
        if m:
            defs.setdefault(int(m.group(2), 0), []).append(m.group(1))
    print(f"===== {s}")
    obj = None
    for l in lines:
        st = l.strip()
        m = re.match(r"beginobjective\((\d+),\s*\w+,\s*\(?([^)]*)\)?\)\s*//\s*(.*)", st)
        if m:
            ds = "/".join(d for d in ("A", "SA", "PA") if f"DIFFBIT_{d}" in m.group(2))
            obj = f"  OBJ{m.group(1)} [{ds}] {m.group(3)}"
            print(obj)
            continue
        if obj and st.startswith("endobjective"):
            obj = None; continue
        if obj and st:
            print("      " + st.split("//")[0].strip())
    func = None
    seen = set()
    for l in lines:
        st = l.strip().split("//")[0].strip()
        m = re.match(r"u8 (func\w+)\[\]", st)
        if m:
            func = m.group(1); continue
        if not func:
            continue
        hit = None
        if re.match(r"if_chr_(has_object|weapon_equipped)\(", st) and any(p in st for p in PLAYERS):
            hit = st
        elif re.match(r"if_(weapon_thrown_on_object|weapon_thrown|ammo_quantity_lt|has_gun)\(", st):
            hit = st
        elif re.match(r"(remove_weapon_from_inventory|give_object_to_chr)\(", st) and any(p in st for p in PLAYERS):
            hit = st
        if hit:
            key = (func, re.sub(r"/\*goto\*/\s*0x\w+", "", hit))
            if key in seen:
                continue
            seen.add(key)
            print(f"    {func}: {key[1]}")

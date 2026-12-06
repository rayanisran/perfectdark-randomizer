"""Compare survey command indices with the game's loaded props (build/propdump/props-<stage>.txt)."""
import re, sys
sys.path.insert(0, ".")
from randomizer import levels, seedfile
import importlib.util
spec = importlib.util.spec_from_file_location("sv", "randomizer/survey/survey.py")
src = open("randomizer/survey/survey.py", encoding="utf-8").read().split("summary = []")[0]
ns = {"__name__": "x"}
sys.argv = ["x", "."]
exec(src, ns)
C = seedfile.constants()
for lv in levels.ALL:
    lines = ns["preprocess"](open(f"src/setups/setup{lv.setup}.c", encoding="latin1").read())
    cmds, buf, inp = [], "", False
    for l in lines:
        st = l.strip().split("//")[0].strip()
        if st.startswith("u32 props[]"):
            inp = True; continue
        if not inp or not st:
            continue
        if st.startswith("endprops") or st == "};":
            break
        buf = (buf + " " + st).strip()
        if buf.count("(") > buf.count(")"):
            continue
        cmds.append(buf); buf = ""
    game = [l.split() for l in open(f"build/propdump/props-{lv.stage:02x}.txt")]
    first = None
    for i, c in enumerate(cmds):
        m = re.match(r"\w+\(0x[0-9a-fA-F]+,\s*(MODEL_\w+)", c)
        if not m:
            continue
        want = C.get(m.group(1))
        got = int(game[i][2]) if i < len(game) else None
        if want != got:
            first = (i, c[:70], got)
            break
    print(f"{lv.name:22} survey {len(cmds):4}  game {len(game):4}  " + ("OK" if first is None and len(cmds) == len(game) else f"FIRST MISMATCH {first}"))

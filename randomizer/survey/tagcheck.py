import re, sys, importlib.util
spec = importlib.util.spec_from_file_location("sv", sys.argv[2]); 
src = open(sys.argv[2]).read()
# reuse preprocess/args only
ns = {}
exec(src.split("def survey(s):")[0].replace("ROOT = sys.argv[1]", "ROOT = r'%s'" % sys.argv[1]).replace("LIST = sys.argv[2] if len(sys.argv) > 2 else None", "LIST=None"), ns)
for s in sys.argv[3:]:
    lines = ns["preprocess"](open(f"{sys.argv[1]}/src/setups/setup{s}.c", encoding="latin1").read())
    defs = {}
    for l in lines:
        m = re.match(r"\s*#define\s+(OBJ_\w+)\s+(0x[0-9a-fA-F]+|\d+)", l)
        if m: defs[m.group(1)] = int(m.group(2), 0)
    cmds, buf, inp = [], "", False
    for l in lines:
        st = l.strip().split("//")[0].strip()
        if st.startswith("u32 props[]"): inp = True; continue
        if not inp or not st: continue
        if st.startswith("endprops") or st == "};": break
        buf = (buf + " " + st).strip()
        if buf.count("(") > buf.count(")"): continue
        cmds.append(buf); buf = ""
    tagto = {}
    for i, st in enumerate(cmds):
        m = re.match(r"tag\((\w+),\s*(-?\d+)\)", st)
        if m: tagto.setdefault(defs[m.group(1)] if m.group(1) in defs else int(m.group(1), 0), i + int(m.group(2)))
    bad = 0
    for name, t in sorted(defs.items(), key=lambda x: x[1]):
        i = tagto.get(t)
        tgt = cmds[i] if i is not None and 0 <= i < len(cmds) else "<none>"
        kind = tgt.split("(")[0]
        model = (re.findall(r"MODEL_(\w+)", tgt) or [""])[0]
        w = (re.findall(r"WEAPON_(\w+)", tgt) or [""])[-1]
        print(f"{s:5} {name:28} 0x{t:02x} -> {kind:12} {model:22} {w}")

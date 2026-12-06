"""Print the script context that sets a stage flag. Usage: python -I setter.py <repo> <setup> <FLAG> [lines]"""
import re, sys

root, s, flag = sys.argv[1:4]
n = int(sys.argv[4]) if len(sys.argv) > 4 else 24
lines = open(f"{root}/src/setups/setup{s}.c", encoding="latin1").read().splitlines()
func, start = None, 0
for i, l in enumerate(lines):
    m = re.match(r"u8 (func\w+)\[\]", l.strip())
    if m:
        func, start = m.group(1), i
    if f"set_stage_flag({flag})" in l:
        print(f"## {s} {func}")
        for x in lines[max(start, i - n): i + 1]:
            st = x.strip()
            if st and not re.match(r"(set_lights|play_|speak|dprint|show_hudmsg|//)", st):
                print("   " + st)
        print()

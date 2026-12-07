"""Sum the code and data a linker map keeps from libcoremqtt.a, per object.

    python3 size/mapsize.py build/size/mqtt5/map.txt
"""
import re
import sys
from collections import Counter

lines = open(sys.argv[1]).read().split("\n")
start = next(i for i, line in enumerate(lines) if line.startswith("Linker script and memory map"))
kept: Counter[str] = Counter()
section = None
for line in lines[start:]:
    one = re.match(r"^ (\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)", line)
    if one:
        name, addr, size, obj = one.groups()
    else:
        alone = re.match(r"^ (\.\S+)\s*$", line)
        if alone:
            section = alone.group(1)
            continue
        cont = re.match(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)", line)
        if not (cont and section):
            section = None
            continue
        name, (addr, size, obj) = section, cont.groups()
        section = None
    if "libcoremqtt.a" in obj and int(addr, 16) and not name.startswith((".debug", ".comment", ".ARM.attr")):
        kept[re.search(r"\((.*)\)", obj).group(1)] += int(size, 16)
for obj, size in sorted(kept.items()):
    print(f"  {obj:32} {size:6}")
print(f"  {'coreMQTT, linked':32} {sum(kept.values()):6}")

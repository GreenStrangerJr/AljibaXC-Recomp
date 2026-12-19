# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the rebuilt module with the original; report mismatches by section."""
import hashlib, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from prx import Prx

built, orig = (open(f, "rb").read() for f in sys.argv[1:3])
h = lambda b: hashlib.sha1(b).hexdigest()
if built == orig:
    print(f"OK  {sys.argv[1]} matches ({h(built)})")
    sys.exit(0)
print(f"MISMATCH  built {h(built)} ({len(built):#x} bytes) vs original {h(orig)} ({len(orig):#x})")
p = Prx(sys.argv[2])
diffs = [i for i in range(min(len(built), len(orig))) if built[i] != orig[i]]
if len(built) != len(orig):
    print(f"  size differs by {len(built) - len(orig):+#x}")
if diffs:
    first = diffs[0]
    sec = next((s.name for s in p.sections if s.size and s.offset <= first < s.offset + s.size), "?")
    vram = first - p.seg_off
    print(f"  {len(diffs)} differing bytes; first at file {first:#x} (vram {vram:#x}, {sec})")
sys.exit(1)

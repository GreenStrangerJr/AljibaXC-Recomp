# SPDX-License-Identifier: GPL-2.0-or-later
"""Tag functions by subsystem from the system libraries they reach.

1. Direct: a function calling stubs of one subsystem gets that tag.
2. Propagation: a caller whose tagged callees are all one subsystem (and
   who calls nothing untagged except leaf helpers) inherits the tag, up to
   2 levels. Mixed callers stay untagged.
3. Thin wrappers (<=0x40 bytes, exactly one stub call) are named after it.
Writes config/subsystems.txt (symbol_addrs format, merged by gen_symbols).
"""
import collections, json, os

LIB2SUB = {
    "IoFileMgrForUser": "io", "sceUmdUser": "umd", "StdioForUser": "io",
    "ThreadManForUser": "thread", "Kernel_Library": "thread",
    "SysMemUserForUser": "mem", "ModuleMgrForUser": "module",
    "LoadExecForUser": "sys", "UtilsForUser": "sys", "sceSuspendForUser": "sys",
    "scePower": "sys",
    "sceGe_user": "gfx", "sceDisplay": "gfx",
    "sceCtrl": "pad",
    "sceUtility": "util",  # savedata / OSK / dialogs
    "sceMpeg": "movie",
    "sceAudio": "snd", "sceAtrac3plus": "snd", "sceSasCore": "snd",
    "sceNet": "net", "sceNetAdhoc": "net", "sceNetAdhocctl": "net",
    "sceNetAdhocMatching": "net",
}

funcs = json.load(open("build/funcs.json"))
by_addr = {f["addr"]: f for f in funcs}
names = {}
for l in open("config/symbol_addrs.txt"):
    names[int(l.split("=")[1].split(";")[0], 16)] = l.split("=")[0].strip()
stub_addrs = {a for a, n in names.items() if a >= 0x22E640 and a < 0x22ECE0}

tag, how = {}, {}
for f in funcs:
    subs = {LIB2SUB.get(l, "sys") for l in f["libs"]}
    if len(subs) == 1:
        tag[f["addr"]] = subs.pop(); how[f["addr"]] = "direct"

for level in (1, 2):
    new = {}
    for f in funcs:
        if f["addr"] in tag: continue
        callees = [c for c in f["calls"] if c in by_addr]
        tagged = {tag[c] for c in callees if c in tag}
        untagged = [c for c in callees if c not in tag and by_addr[c]["calls"]]
        if len(tagged) == 1 and not untagged:
            new[f["addr"]] = tagged.pop()
    for a, t in new.items():
        tag[a] = t; how[a] = f"prop{level}"

lines, stats = [], collections.Counter()
for a in sorted(tag):
    f, t = by_addr[a], tag[a]
    if a == 0x22E278: continue  # keep module_start
    stub_calls = [c for c in f["calls"] if c in stub_addrs]
    if how[a] == "direct" and f["size"] <= 0x40 and len(f["calls"]) == 1 and stub_calls:
        n = f"{t}_{names[stub_calls[0]]}_wrap"
    else:
        n = f"{t}_func_{a:08X}"
    lines.append(f"{n} = 0x{a:08X}; // type:func\n")
    stats[(t, how[a])] += 1
open("config/subsystems.txt", "w").writelines(lines)

per = collections.defaultdict(dict)
for (t, h), c in stats.items(): per[t][h] = c
print(f"{len(lines)} functions tagged")
for t in sorted(per, key=lambda t: -sum(per[t].values())):
    print(f"  {t:7} {sum(per[t].values()):4}  {per[t]}")
print("wrappers:", sum(1 for l in lines if "_wrap" in l))

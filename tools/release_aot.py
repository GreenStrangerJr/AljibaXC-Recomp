#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the game code (AOT C++) for another release of the game than the
European one, which the build scripts generate themselves (docs/REGION_SUPPORT.md).

    release_aot.py --iso US.iso --deps deps --psp-recomp psp_recomp[.exe]
                   --sotn-tool sotn_overlays[.exe] --cmake-args deps/us/cmake_args.txt
    release_aot.py --from-deps us ...   (again, from the programs copied out before)
    release_aot.py --iso US.iso --korea-iso KR.iso ...   (the US package with Korea)

The disc image's BOOT.BIN tells the release (the table below). Its programs go
into deps/<release>/ and their code into deps/<release>/aot*, each with the
release's own symbol prefix (the US package: build_windows.ps1 -Region US):

    BOOT.BIN  -> <id>/aot/gen       --prefix <id> --main-corpus (host hooks: config/boot_hooks_<id>.txt)
    PCE.ELF   -> <id>/aot_pce/gen   --prefix <id>_pce
    PEKE.ELF  -> <id>/aot_peke/gen  --prefix <id>_peke
    PS.ELF    -> <id>/aot_ps/main   --prefix <id>_ps_main, overlays <id>/aot_ps/ovl/<name>
                 (--prefix <id>_ps_<name>), table <id>/aot_ps/sotn_overlays_<id>.inc
                 (SOTN_OVERLAYS_<ID>)

Code already generated from the same files, generator and hooks is kept. The
CMake arguments for the host build are written to --cmake-args, one per line.
Python 3 only: the disc image is read directly (tools/iso_extract.py), not mounted.
"""
import argparse, hashlib, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import iso_extract  # noqa: E402

# Releases built here: BOOT.BIN SHA-1 -> (id, name). The European release (ULES00841
# v1.03, config/boot.sha1) is built by the build scripts themselves.
RELEASES = {
    "c2fc9a5bbee7403183ad879eb6c7b71f8cc67096": ("us", "USA, ULUS10277 v1.02"),
}

# Korea (ULKS46155 v2.00) runs the US code (docs/REGION_SUPPORT.md): its four programs
# differ from the US ones only in these words (file offsets: two disc ID strings, the
# saves' parental level, and in BOOT.BIN two swapped icon positions), which the host
# makes good (release.cpp, hle_system.cpp). Only its SOTN overlays that differ are
# compiled, as extras in the US table (us_ps_kr_*). --korea-iso checks all of this.
KOREA_BOOT_SHA1 = "d1ef509c0132c7f0f77bc5f532b22ea5f69a6273"
KOREA_WORDS = {
    "BOOT.BIN": {0x2A9D4, 0x2AED0, 0x58964, 0x5899C, 0x27BF54, 0x27BF58, 0x27BF5C, 0x2C743C, 0x2C7440, 0x2C7444},
    "PCE.ELF": {0xC636C, 0xC6868, 0x305288, 0x30528C, 0x305290},
    "PEKE.ELF": {0x17614, 0x17B10, 0x6DB68, 0x6DB6C, 0x6DB70},
    "PS.ELF": {0x2E398, 0x2E894, 0xA88C0, 0xA88C4, 0xA88C8},
}


def differing_words(a_path, b_path):
    a = open(a_path, "rb").read()
    b = open(b_path, "rb").read()
    if len(a) != len(b):
        return None
    return {i for i in range(0, len(a) - 3, 4) if a[i:i + 4] != b[i:i + 4]}


def take_korea(iso, rdir):
    """Check the Korean disc against the US programs in rdir; copy its SOTN overlays to rdir/kr/PSPBIN."""
    tmp = os.path.join(rdir, "kr-check")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    progs = {"BOOT.BIN": ("PSP_GAME/SYSDIR/BOOT.BIN", os.path.join(rdir, "BOOT.BIN")),
             "PCE.ELF": ("PSP_GAME/USRDIR/res/pce/PCE.ELF", os.path.join(rdir, "PCE.ELF")),
             "PEKE.ELF": ("PSP_GAME/USRDIR/res/peke/PEKE.ELF", os.path.join(rdir, "PEKE.ELF")),
             "PS.ELF": ("PSP_GAME/USRDIR/res/ps/PS.ELF", os.path.join(rdir, "ps", "PS.ELF"))}
    for prog, (src, us_path) in progs.items():
        kr_path = os.path.join(tmp, prog)
        if not extract(iso, [(src, kr_path)]):
            sys.exit(f"release_aot: {iso} has no {src}")
        if prog == "BOOT.BIN" and sha(kr_path, "sha1") != KOREA_BOOT_SHA1:
            sys.exit(f"release_aot: {iso} is not the Korean release (ULKS46155 v2.00)")
        diff = differing_words(us_path, kr_path)
        if diff != KOREA_WORDS[prog]:
            sys.exit(f"release_aot: the Korean {prog} differs from the US one beyond the known words "
                     f"(docs/REGION_SUPPORT.md): it cannot run on the US code")
    kr_bin = os.path.join(rdir, "kr", "PSPBIN")
    shutil.rmtree(kr_bin, ignore_errors=True)
    if not extract(iso, [("PSP_GAME/USRDIR/res/ps/PSPBIN/", kr_bin)]):
        sys.exit(f"release_aot: {iso} has no SOTN overlays (res/ps/PSPBIN)")
    shutil.rmtree(tmp, ignore_errors=True)
    print("Korea (ULKS46155 v2.00): its programs differ from the US ones only in the known words")


def sha(path, algo="sha256"):
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def extract(iso, pairs):
    """Copy files (or a directory, source ending in /) out of the disc image; False if any is missing."""
    argv = ["iso_extract", iso]
    for src, dst in pairs:
        argv += [src, dst]
    return iso_extract.main(argv) == 0


def run(cmd, cwd=None, env=None, quiet=False):
    r = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.DEVNULL if quiet else None)
    if r.returncode:
        sys.exit(f"release_aot: failed ({r.returncode}): {' '.join(cmd)}")


def stamp_ok(path, value):
    return os.path.isfile(path) and open(path).read().strip() == value


def gen(recomp, elf, out_dir, prefix, stamp, extra_hash="", hooks="", main_corpus=False, sparse=False, entries=""):
    """psp_recomp <elf> --auto <out_dir> --prefix <prefix>, unless the stamp says it is current.
    sparse: only real resume points are entries into the generated code (generator patch 07);
    entries: the other code addresses the host enters (tools/host_entries.py)."""
    value = (sha(elf) + sha(recomp) + extra_hash + hooks + ("|sparse-entries" if sparse else "")
             + "|span" + os.environ.get("PSPRECOMP_UNIT_SPAN", "") + "|" + entries)
    if stamp_ok(stamp, value) and os.path.isdir(out_dir):
        print(f"AOT code for {os.path.basename(elf)} ({prefix}) already generated; reusing it")
        return
    print(f"== generating AOT C++ from {elf} ({prefix})", flush=True)
    os.makedirs(out_dir, exist_ok=True)
    env = dict(os.environ)
    if hooks:
        env["PSPRECOMP_HOOKS"] = hooks
    else:
        env.pop("PSPRECOMP_HOOKS", None)
    if sparse:
        env["PSPRECOMP_SPARSE_ENTRIES"] = "1"
    else:
        env.pop("PSPRECOMP_SPARSE_ENTRIES", None)
    if entries:
        env["PSPRECOMP_ENTRIES"] = entries
    else:
        env.pop("PSPRECOMP_ENTRIES", None)
    cmd = [recomp, os.path.abspath(elf), "--auto", os.path.abspath(out_dir), "--prefix", prefix]
    if main_corpus:
        cmd.append("--main-corpus")
    run(cmd, env=env)
    os.makedirs(os.path.dirname(stamp), exist_ok=True)
    with open(stamp, "w") as f:
        f.write(value + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--iso")
    src.add_argument("--from-deps", metavar="RELEASE", help="use the programs copied out of the disc before (deps/RELEASE)")
    ap.add_argument("--korea-iso", help="the Korean disc image (with the US release): its differing SOTN overlays as extras")
    ap.add_argument("--deps", required=True)
    ap.add_argument("--psp-recomp", required=True)
    ap.add_argument("--sotn-tool", required=True)
    ap.add_argument("--cmake-args", required=True)
    a = ap.parse_args()
    recomp = os.path.abspath(a.psp_recomp)

    if a.from_deps:
        rid = a.from_deps
        rdir = os.path.join(a.deps, rid)
        names = {r[0]: r[1] for r in RELEASES.values()}
        if rid not in names or not os.path.isfile(os.path.join(rdir, "BOOT.BIN")):
            sys.exit(f"release_aot: no programs copied out for {rid!r} in {rdir}: use --iso the first time")
        name = names[rid]
        if sha(os.path.join(rdir, "BOOT.BIN"), "sha1") not in RELEASES:
            sys.exit(f"release_aot: {rdir}/BOOT.BIN is not a release built here")
        print(f"release: {name} (programs in {rdir})")
        have_pce = os.path.isfile(os.path.join(rdir, "PCE.ELF"))
        have_peke = os.path.isfile(os.path.join(rdir, "PEKE.ELF"))
        have_ps = os.path.isfile(os.path.join(rdir, "ps", "PS.ELF")) and os.path.isdir(os.path.join(rdir, "ps", "PSPBIN"))
    else:
        tmp = os.path.join(a.deps, "release-check")
        os.makedirs(tmp, exist_ok=True)
        boot_probe = os.path.join(tmp, "BOOT.BIN")
        if not extract(a.iso, [("PSP_GAME/SYSDIR/BOOT.BIN", boot_probe)]):
            sys.exit(f"release_aot: {a.iso} has no PSP_GAME/SYSDIR/BOOT.BIN")
        digest = sha(boot_probe, "sha1")
        if digest not in RELEASES:
            with open(boot_probe, "rb") as f:
                plain = f.read(4) == b"\x7fELF"
            hint = "" if plain else " (blank or encrypted: a PSN image; use the disc image to build)"
            sys.exit(f"release_aot: this disc's BOOT.BIN (SHA-1 {digest}) is not a release built here{hint}")
        rid, name = RELEASES[digest]
        print(f"release: {name}")
        rdir = os.path.join(a.deps, rid)
        os.makedirs(os.path.join(rdir, "ps", "PSPBIN"), exist_ok=True)
        shutil.move(boot_probe, os.path.join(rdir, "BOOT.BIN"))
        shutil.rmtree(tmp, ignore_errors=True)
        have_pce = extract(a.iso, [("PSP_GAME/USRDIR/res/pce/PCE.ELF", os.path.join(rdir, "PCE.ELF"))])
        have_peke = extract(a.iso, [("PSP_GAME/USRDIR/res/peke/PEKE.ELF", os.path.join(rdir, "PEKE.ELF"))])
        have_ps = extract(a.iso, [("PSP_GAME/USRDIR/res/ps/PS.ELF", os.path.join(rdir, "ps", "PS.ELF")),
                                  ("PSP_GAME/USRDIR/res/ps/PSPBIN/", os.path.join(rdir, "ps", "PSPBIN"))])

    if a.korea_iso:
        if rid != "us":
            sys.exit("release_aot: --korea-iso goes with the US release")
        if not (have_pce and have_peke and have_ps):
            sys.exit("release_aot: --korea-iso needs the US disc's four programs")
        take_korea(a.korea_iso, rdir)

    args = []
    hooks_file = os.path.join(ROOT, "config", f"boot_hooks_{rid}.txt")
    hooks = ",".join(l.strip() for l in open(hooks_file) if l.strip() and not l.startswith("#"))
    gen(recomp, os.path.join(rdir, "BOOT.BIN"), os.path.join(rdir, "aot", "gen"), rid,
        os.path.join(rdir, "aot", "program.sha256"), hooks=hooks, main_corpus=True, sparse=True,
        entries=subprocess.run([sys.executable, os.path.join(ROOT, "tools", "host_entries.py"), "--release", rid],
                               check=True, capture_output=True, text=True).stdout.strip())
    args.append(f"-DALJIBAXC_AOT_{rid.upper()}_DIR={os.path.abspath(os.path.join(rdir, 'aot', 'gen'))}")
    for ok, prog, elf in ((have_pce, "pce", "PCE.ELF"), (have_peke, "peke", "PEKE.ELF")):
        if not ok:
            continue
        out = os.path.join(rdir, f"aot_{prog}")
        gen(recomp, os.path.join(rdir, elf), os.path.join(out, "gen"), f"{rid}_{prog}", os.path.join(out, "program.sha256"))
        args.append(f"-DALJIBAXC_AOT_{rid.upper()}_{prog.upper()}_DIR={os.path.abspath(os.path.join(out, 'gen'))}")

    if have_ps:
        ps_elf = os.path.join(rdir, "ps", "PS.ELF")
        ps_bin = os.path.join(rdir, "ps", "PSPBIN")
        out = os.path.join(rdir, "aot_ps")
        bins = sorted(os.path.join(ps_bin, f) for f in os.listdir(ps_bin) if f.lower().endswith(".bin"))
        tool_src = os.path.join(ROOT, "recomp", "tools", "sotn", "sotn_overlays.cpp")
        # Korea's overlays that differ from these (copied out by --korea-iso, kept for reruns).
        kr_dir = os.path.join(rdir, "kr", "PSPBIN")
        kr_bins = []
        if os.path.isdir(kr_dir):
            ours = {os.path.basename(b).lower(): sha(b) for b in bins}
            kr_bins = sorted(os.path.join(kr_dir, f) for f in os.listdir(kr_dir)
                             if f.lower().endswith(".bin") and ours.get(f.lower()) != sha(os.path.join(kr_dir, f)))
        value = "".join([sha(ps_elf), sha(recomp), sha(tool_src), sha(os.path.abspath(__file__))] + [sha(b) for b in bins]
                        + ["|span" + os.environ.get("PSPRECOMP_UNIT_SPAN", "")]
                        + ["|kr:" + os.path.basename(b) + sha(b) for b in kr_bins])
        stamp = os.path.join(rdir, "aot_ps.sha256")
        inc = os.path.join(out, f"sotn_overlays_{rid}.inc")
        if stamp_ok(stamp, value) and os.path.isfile(inc):
            print("AOT code for Symphony of the Night already generated; reusing it")
        else:
            print(f"== generating AOT C++ for Symphony of the Night ({rid}: PS.ELF and its overlays)", flush=True)
            # Generated in place: psp_recomp leaves unchanged files untouched, so a
            # regeneration that changes nothing compiles nothing again.
            prep = os.path.join(rdir, "sotn-prep")
            shutil.rmtree(prep, ignore_errors=True)
            run([os.path.abspath(a.sotn_tool), ps_bin, prep])
            os.makedirs(os.path.join(out, "ovl"), exist_ok=True)
            # The tool names the European table (SOTN_OVERLAYS, ps_<name>): renamed for this release.
            table = open(os.path.join(prep, "sotn_overlays.inc")).read()
            table = table.replace("#define SOTN_OVERLAYS(X)", f"#define SOTN_OVERLAYS_{rid.upper()}(X)")
            table = table.replace("    X(ps_", f"    X({rid}_ps_")
            kr_elfs = []
            if kr_bins:
                # Korea's own versions, compiled as extras (us_ps_kr_<name>, ovl/kr_<name>);
                # the host tells them from the US ones by their hash.
                kr_in = os.path.join(rdir, "sotn-kr-bins")
                kr_prep = os.path.join(rdir, "sotn-kr-prep")
                for d in (kr_in, kr_prep):
                    shutil.rmtree(d, ignore_errors=True)
                os.makedirs(kr_in)
                for b in kr_bins:
                    shutil.copy(b, kr_in)
                run([os.path.abspath(a.sotn_tool), kr_in, kr_prep])
                kr_lines = [l.replace("    X(ps_", f"    X({rid}_ps_kr_") for l in open(os.path.join(kr_prep, "sotn_overlays.inc")).read().split("\n")
                            if l.startswith("    X(ps_")]
                lines = table.split("\n")
                last = max(i for i, l in enumerate(lines) if l.startswith("    X("))
                table = "\n".join(lines[:last + 1] + kr_lines + lines[last + 1:])
                kr_elfs = sorted(f for f in os.listdir(os.path.join(kr_prep, "elf")) if f.endswith(".elf"))
                print(f"  Korea: {len(kr_elfs)} overlays of its own ({', '.join(e[:-4] for e in kr_elfs)})", flush=True)
            with open(inc, "w") as f:
                f.write(table)
            run([recomp, os.path.abspath(ps_elf), "--auto", os.path.abspath(os.path.join(out, "main")),
                 "--prefix", f"{rid}_ps_main"], quiet=True)
            elfs = sorted(f for f in os.listdir(os.path.join(prep, "elf")) if f.endswith(".elf"))
            for i, e in enumerate(elfs, 1):
                stem = e[:-4]
                ident = f"{rid}_ps_" + "".join(c if c.isalnum() else "_" for c in stem)
                print(f"  [{i}/{len(elfs)}] {stem}", flush=True)
                run([recomp, os.path.abspath(os.path.join(prep, "elf", e)), "--auto",
                     os.path.abspath(os.path.join(out, "ovl", stem)), "--prefix", ident], quiet=True)
            for e in kr_elfs:
                stem = e[:-4]
                ident = f"{rid}_ps_kr_" + "".join(c if c.isalnum() else "_" for c in stem)
                print(f"  [Korea] {stem}", flush=True)
                run([recomp, os.path.abspath(os.path.join(rdir, "sotn-kr-prep", "elf", e)), "--auto",
                     os.path.abspath(os.path.join(out, "ovl", "kr_" + stem)), "--prefix", ident], quiet=True)
            keep = {e[:-4] for e in elfs} | {"kr_" + e[:-4] for e in kr_elfs}
            for stale in set(os.listdir(os.path.join(out, "ovl"))) - keep:
                shutil.rmtree(os.path.join(out, "ovl", stale), ignore_errors=True)
            shutil.rmtree(prep, ignore_errors=True)
            shutil.rmtree(os.path.join(rdir, "sotn-kr-bins"), ignore_errors=True)
            shutil.rmtree(os.path.join(rdir, "sotn-kr-prep"), ignore_errors=True)
            with open(stamp, "w") as f:
                f.write(value + "\n")
        args.append(f"-DALJIBAXC_AOT_{rid.upper()}_PS_DIR={os.path.abspath(out)}")

    os.makedirs(os.path.dirname(os.path.abspath(a.cmake_args)), exist_ok=True)
    with open(a.cmake_args, "w") as f:
        f.write("\n".join(args) + "\n")
    print(f"{name}: {len(args)} generated sets ({a.cmake_args})")


if __name__ == "__main__":
    main()

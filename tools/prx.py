# SPDX-License-Identifier: GPL-2.0-or-later
"""Minimal parser for PSP PRX (ELF type 0xFFA0) modules.

Reads sections, the module info block, import stubs (.lib.stub) and the
PSP-style relocation sections (type 0x700000A0). Used by the other tools.
"""
import struct
from dataclasses import dataclass, field

SHT_PRXREL = 0x700000A0


@dataclass
class Section:
    idx: int
    name: str
    type: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int
    info: int


@dataclass
class Import:
    lib: str
    version: int
    attr: int
    stubs: list = field(default_factory=list)  # (stub_vram, nid)


class Prx:
    def __init__(self, path):
        self.path = path
        self.data = open(path, "rb").read()
        d = self.data
        if d[:4] != b"\x7fELF":
            raise ValueError(f"{path}: not an ELF (encrypted ~PSP EBOOT? use BOOT.BIN)")
        (self.e_type, self.e_machine, _, self.e_entry, self.e_phoff, self.e_shoff,
         self.e_flags, _, _, self.e_phnum, _, self.e_shnum, self.e_shstrndx) = \
            struct.unpack_from("<HHIIIIIHHHHHH", d, 16)
        self.phdrs = [struct.unpack_from("<8I", d, self.e_phoff + i * 32)
                      for i in range(self.e_phnum)]
        raw = [struct.unpack_from("<10I", d, self.e_shoff + i * 40)
               for i in range(self.e_shnum)]
        strtab_off = raw[self.e_shstrndx][4]
        self.sections = []
        for i, s in enumerate(raw):
            self.sections.append(Section(i, self._cstr(strtab_off + s[0]), s[1], s[2],
                                         s[3], s[4], s[5], s[6], s[7]))
        # Single LOAD segment: vram -> file offset is vram + p_offset
        self.seg_off = self.phdrs[0][1]
        self.seg_filesz = self.phdrs[0][4]
        self.seg_memsz = self.phdrs[0][5]

    def _cstr(self, off):
        end = self.data.index(b"\0", off)
        return self.data[off:end].decode("latin-1")

    def sec(self, name):
        for s in self.sections:
            if s.name == name:
                return s
        return None

    def v2o(self, vram):
        return vram + self.seg_off

    def u32(self, vram):
        return struct.unpack_from("<I", self.data, self.v2o(vram))[0]

    def vstr(self, vram):
        return self._cstr(self.v2o(vram))

    def module_info(self):
        s = self.sec(".rodata.sceModuleInfo")
        attr, ver = struct.unpack_from("<HH", self.data, s.offset)
        name = self.data[s.offset + 4:s.offset + 32].split(b"\0")[0].decode()
        gp, ent, ent_end, stub, stub_end = struct.unpack_from("<5I", self.data, s.offset + 32)
        return dict(attr=attr, version=ver, name=name, gp=gp, lib_ent=ent,
                    lib_ent_end=ent_end, lib_stub=stub, lib_stub_end=stub_end)

    def imports(self):
        mi = self.module_info()
        out, p = [], mi["lib_stub"]
        while p < mi["lib_stub_end"]:
            o = self.v2o(p)
            name_p, ver, attr, ln, nvar, nfunc, nid_p, stub_p = \
                struct.unpack_from("<IHHBBHII", self.data, o)
            imp = Import(self.vstr(name_p) if name_p else "?", ver, attr)
            for i in range(nfunc):
                imp.stubs.append((stub_p + i * 8, self.u32(nid_p + i * 4)))
            out.append(imp)
            p += ln * 4
        return out

    def relocs(self):
        """Yield (target_section_name, r_offset, type, ofs_base, addr_base)."""
        for s in self.sections:
            if s.type != SHT_PRXREL:
                continue
            # PSP quirk: sh_info is off by two; a .rel.X section always
            # immediately follows the section X it relocates.
            tgt = self.sections[s.idx - 1].name
            for i in range(s.size // 8):
                off, info = struct.unpack_from("<II", self.data, s.offset + i * 8)
                yield tgt, off, info & 0xFF, (info >> 8) & 0xFF, (info >> 16) & 0xFF


if __name__ == "__main__":
    import sys, collections
    p = Prx(sys.argv[1] if len(sys.argv) > 1 else "BOOT.BIN")
    print("entry", hex(p.e_entry), "module", p.module_info())
    for s in p.sections:
        print(f"  [{s.idx:2}] {s.name:28} type={s.type:#x} addr={s.addr:#08x} off={s.offset:#08x} size={s.size:#x}")
    imps = p.imports()
    print(len(imps), "import libs,", sum(len(i.stubs) for i in imps), "stubs")
    for i in imps:
        print(f"  {i.lib:28} {len(i.stubs):3} funcs")
    c = collections.Counter((t, ty) for t, _, ty, _, _ in p.relocs())
    print("relocs:", dict(c))

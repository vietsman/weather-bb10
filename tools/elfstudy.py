#!/usr/bin/env python3
"""Local static study of a QNX ARM ELF shared object without REA/Hopper.

- parses ELF32 sections,
- recovers function ranges from .ARM.exidx (prel31),
- disassembles Thumb-2 with capstone,
- resolves PC-relative literal loads to strings,
- for a selected function: lists the strings it loads,
- for a selected string: lists the functions that load it.

Usage:
  elfstudy.py <elf> func <address>     # strings used by the function
  elfstudy.py <elf> str  <substring>   # functions loading a matching string
"""
import struct
import sys

import capstone

PT_LOAD = 1


class Elf:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        assert d[:4] == b"\x7fELF" and d[4] == 1 and d[5] == 1, "ELF32 LE only"
        self.e_shoff = struct.unpack_from("<I", d, 32)[0]
        self.e_shentsize = struct.unpack_from("<H", d, 46)[0]
        self.e_shnum = struct.unpack_from("<H", d, 48)[0]
        self.e_shstrndx = struct.unpack_from("<H", d, 50)[0]
        self.e_phoff = struct.unpack_from("<I", d, 28)[0]
        self.e_phentsize = struct.unpack_from("<H", d, 42)[0]
        self.e_phnum = struct.unpack_from("<H", d, 44)[0]
        self.sections = {}
        shstr = self._section_raw(self.e_shstrndx)
        strtab_off = shstr[4]
        for i in range(self.e_shnum):
            sh = self._section_raw(i)
            name_off, sh_type, sh_flags, sh_addr, sh_offset, sh_size = sh[:6]
            name = self._cstr_at(strtab_off + name_off)
            self.sections[name] = {"type": sh_type, "addr": sh_addr,
                                   "offset": sh_offset, "size": sh_size}
        self.segments = []
        for i in range(self.e_phnum):
            o = self.e_phoff + i * self.e_phentsize
            p_type, p_offset, p_vaddr, _, p_filesz, _, _, _ = struct.unpack_from("<8I", d, o)
            if p_type == PT_LOAD:
                self.segments.append((p_vaddr, p_offset, p_filesz))

    def _section_raw(self, i):
        o = self.e_shoff + i * self.e_shentsize
        return struct.unpack_from("<10I", self.data, o)

    def _cstr_at(self, off):
        end = self.data.index(b"\0", off)
        return self.data[off:end].decode("latin-1")

    def off(self, addr):
        for v, o, sz in self.segments:
            if v <= addr < v + sz:
                return o + (addr - v)
        return None

    def u32(self, addr):
        o = self.off(addr)
        return struct.unpack_from("<I", self.data, o)[0] if o is not None else None

    def cstr(self, addr):
        o = self.off(addr)
        if o is None:
            return None
        end = self.data.find(b"\0", o)
        s = self.data[o:end]
        if s and all(32 <= c < 127 for c in s):
            return s.decode("latin-1")
        return None

    def functions(self):
        """(start, end) ranges from .ARM.exidx, ordered."""
        sec = self.sections.get(".ARM.exidx")
        if not sec:
            return []
        starts = []
        for i in range(sec["size"] // 8):
            entry_addr = sec["addr"] + i * 8
            word = struct.unpack_from("<I", self.data, sec["offset"] + i * 8)[0]
            if word == 1:  # EXIDX_CANTUNWIND
                continue
            prel31 = word & 0x7FFFFFFF
            if prel31 & 0x40000000:
                prel31 -= 0x80000000
            start = (entry_addr + prel31) & 0xFFFFFFFF
            starts.append(start)
        starts = sorted(set(starts))
        return [(s, starts[i + 1] if i + 1 < len(starts) else
                 self.sections.get(".text", {}).get("addr", 0) + self.sections.get(".text", {}).get("size", 0))
                for i, s in enumerate(starts)]


def disasm_function(elf, start, end):
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    code = elf.data[elf.off(start):elf.off(start) + (end - start)]
    return list(md.disasm(code, start))


def literal_loads(elf, insns):
    """Resolve PC-relative string references.

    Thumb code loads a literal with `ldr rX, [pc, #imm]` and later adds the PC
    (`add rX, pc`). The pair often addresses a data/GOT table, so a candidate
    counts as a string only when the computed target reads back as printable
    text.
    """
    out = []
    pending = {}
    for ins in insns:
        if ins.mnemonic.startswith("ldr") and "[pc" in ins.op_str:
            reg = ins.op_str.split(",")[0].strip()
            try:
                imm = int(ins.op_str.split("#")[-1].rstrip("]"), 0)
            except ValueError:
                continue
            pool = ((ins.address + 4) & ~3) + imm
            pending[reg] = elf.u32(pool)
            continue
        if ins.mnemonic.startswith("add") and ins.op_str.endswith(", pc"):
            reg = ins.op_str.split(",")[0].strip()
            val = pending.pop(reg, None)
            if val is not None:
                target = (ins.address + 4) + val
                if elf.cstr(target):
                    out.append((ins.address, target))
            continue
    return out


def func_strings(elf, start, end):
    insns = disasm_function(elf, start, end)
    found = []
    for addr, val in literal_loads(elf, insns):
        s = elf.cstr(val)
        if s:
            found.append((addr, val, s))
    return found


def main():
    elf = Elf(sys.argv[1])
    mode = sys.argv[2]
    if mode == "func":
        target = int(sys.argv[3], 0)
        for s, e in elf.functions():
            if s <= target < e:
                print(f"function {s:#x}-{e:#x}")
                for addr, val, sstr in func_strings(elf, s, e):
                    if len(sstr) >= 4:
                        print(f"  {addr:#08x} -> {val:#08x} {sstr!r}")
                return
        print("address not in any exidx function", file=sys.stderr)
        sys.exit(1)
    elif mode == "str":
        needle = sys.argv[3]
        for s, e in elf.functions():
            for addr, val, sstr in func_strings(elf, s, e):
                if needle.lower() in sstr.lower():
                    print(f"function {s:#x}-{e:#x}  {addr:#08x} {sstr!r}")


if __name__ == "__main__":
    main()

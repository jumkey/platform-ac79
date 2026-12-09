#!/usr/bin/env python3
"""
Convert an ELF32 binary to a flat flash payload using exact LMA offsets for
all SHT_PROGBITS + SHF_ALLOC sections (preserving alignment gaps and RAM LMAs).
"""

import argparse
import struct
import sys

PT_LOAD = 1
SHT_PROGBITS = 1
SHF_ALLOC = 0x2


def elf_to_bin(elf_path: str, bin_path: str, base_lma: int) -> None:
    with open(elf_path, "rb") as f:
        data = f.read()

    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise RuntimeError(f"Unsupported ELF format: {elf_path}")

    e_phoff, e_shoff = struct.unpack_from("<II", data, 28)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", data, 42)

    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = struct.unpack_from("<8I", data, off)
        if p_type == PT_LOAD and p_filesz > 0:
            phdrs.append((p_offset, p_vaddr, p_paddr, p_filesz))

    shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, *_rest = struct.unpack_from("<10I", data, off)
        if sh_type == SHT_PROGBITS and (sh_flags & SHF_ALLOC) and sh_size > 0:
            shdrs.append((sh_name, sh_addr, sh_offset, sh_size))

    shstr_off = struct.unpack_from("<I", data, e_shoff + e_shstrndx * e_shentsize + 16)[0]

    placed = []
    max_end = 0
    for sh_name, sh_addr, sh_offset, sh_size in shdrs:
        name_end = data.find(b"\x00", shstr_off + sh_name)
        sec_name = data[shstr_off + sh_name : name_end].decode("ascii", errors="replace")

        lma = None
        for p_offset, p_vaddr, p_paddr, p_filesz in phdrs:
            if p_offset <= sh_offset and sh_offset + sh_size <= p_offset + p_filesz:
                lma = p_paddr + (sh_offset - p_offset)
                break
        if lma is None:
            raise RuntimeError(f"Section {sec_name} not backed by PT_LOAD")
        if lma < base_lma:
            raise RuntimeError(f"Section {sec_name} LMA 0x{lma:08x} < base 0x{base_lma:08x}")

        rel = lma - base_lma
        placed.append((sec_name, sh_addr, lma, rel, sh_size, data[sh_offset : sh_offset + sh_size]))
        if rel + sh_size > max_end:
            max_end = rel + sh_size

    out = bytearray(b"\xff" * ((max_end + 3) & ~3))
    for sec_name, sh_addr, lma, rel, sh_size, raw in placed:
        out[rel : rel + sh_size] = raw
        print(f"[elf2bin] {sec_name:<10s} vma=0x{sh_addr:08x} lma=0x{lma:08x} off=0x{rel:05x} size=0x{sh_size:x}")

    with open(bin_path, "wb") as f:
        f.write(out)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("elf")
    parser.add_argument("bin")
    parser.add_argument("--base", default="0x02000120")
    args = parser.parse_args()
    elf_to_bin(args.elf, args.bin, int(args.base, 0))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

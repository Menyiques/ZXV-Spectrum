#!/usr/bin/env python3
"""mkzxv.py - Hace un .zxv (spec §9.2) a partir de un ELF y su binario.

uso: mkzxv.py programa.elf programa.bin salida.zxv NOMBRE [modo]
Lee load_addr, entry y el BSS de los símbolos del ELF con riscv64-unknown-elf-nm.
"""
import struct, subprocess, sys, zlib

elf, binf, outf, name = sys.argv[1:5]
mode = int(sys.argv[5]) if len(sys.argv) > 5 else 0
syms = {}
for line in subprocess.run(["riscv64-unknown-elf-nm", elf], capture_output=True, text=True, check=True).stdout.splitlines():
    p = line.split()
    if len(p) == 3:
        syms[p[2]] = int(p[0], 16)
img = open(binf, "rb").read()
load = 0x20034000
entry = syms["_start"]
img_end = syms["__image_end"]
img = img[: img_end - load]
bss = syms["__zxv_end"] - img_end
hdr = struct.pack("<4sHHIIIIIBBHI28sII", b"ZXV1", 72, 1, load, entry, len(img), bss, 0,
                  mode, 0, 0, zlib.crc32(img) & 0xFFFFFFFF, name.encode()[:27], 0, 0)
assert len(hdr) == 72
open(outf, "wb").write(hdr + img)
print(f"{outf}: imagen {len(img)} B, BSS {bss} B, entrada {entry:#x}")

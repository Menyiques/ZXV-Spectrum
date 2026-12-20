#!/bin/sh
# Compila spectrum.zxv (un Spectrum 48K y 128K como programa nativo de ZX-V) con el
# SDK de ZX-V. z80.c y z80.h son el núcleo Z80 de ZXC (código propio);
# out/z80_fast.c sale de z80.c con la memoria en línea, que es más rápido:
# zmap[a >> 14][a] (spectrum.c pone los bancos de 16 KB en zmap), con la
# contención de la ULA (ula.h) en las páginas contendidas.
set -e
export PATH=/c/msys64/mingw64/bin:$PATH
cd "$(dirname "$0")"
SDK=../third_party/zxv_sdk
MARCH=rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp
mkdir -p out
{
  echo '#include <stdint.h>'
  echo '#include "ula.h"'
  echo '#include "z80.h"'
  echo 'void z80f_reset(Z80 *z);'
  echo '#define ZRD(a) ({ uint16_t a_ = (uint16_t)(a); if (zcont[a_ >> 14]) z->cyc += ula_delay(z->cyc); zmap[a_ >> 14][a_]; })'
  echo '#define ZWR(a, v) do { uint16_t a_ = (a); if (zcont[a_ >> 14]) z->cyc += ula_delay(z->cyc); if (a_ >= 0x4000) zmap[a_ >> 14][a_] = (v); } while (0)'
  sed -e 's/z->bus\.mem_read(z->bus\.ctx, \([^;]*\));/ZRD(\1);/' \
      -e 's/z->bus\.mem_write(z->bus\.ctx, a, v);/ZWR(a, v);/' \
      -e 's/if (z->bus\.mem_idle) z->bus\.mem_idle(z->bus\.ctx, a, n);/if (zcont[a >> 14]) { while (n--) z->cyc += ula_delay(z->cyc) + 1; return; }/' \
      -e 's/\bz80_\(init\|reset\|step\|int\|nmi\)\b/z80f_\1/g' z80.c
} > out/z80_fast.c
riscv64-unknown-elf-gcc -O2 -march=$MARCH -mabi=ilp32 -ffreestanding -fno-builtin -Wall \
  -nostdlib -nostartfiles -I$SDK/include -I. -T $SDK/zxv.ld -Wl,--gc-sections \
  $SDK/crt0.S spectrum.c out/z80_fast.c -lgcc -o out/spectrum.elf
riscv64-unknown-elf-objcopy -O binary -j .text -j .rodata -j .data -j .tdata out/spectrum.elf out/spectrum.bin
riscv64-unknown-elf-size out/spectrum.elf
python ../tools/mkzxv.py out/spectrum.elf out/spectrum.bin out/spectrum.zxv SPECTRUM 1

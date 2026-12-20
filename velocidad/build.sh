#!/bin/sh
# Compila zxvz80.zxv (prueba de velocidad del Z80 en ZX-V) con el SDK de ZX-V.
# ../z80.c y ../z80.h son el núcleo de ZXC (código propio); z80_fast.c sale
# de ../z80.c con la memoria en línea (variante B).
set -e
export PATH=/c/msys64/mingw64/bin:$PATH
cd "$(dirname "$0")"
SDK=../../third_party/zxv_sdk
MARCH=rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp
mkdir -p out
{
  echo '#include <stdint.h>'
  echo 'extern uint8_t zmem[65536];'
  echo '#include "z80.h"'; echo 'void z80f_reset(Z80 *z);'
  echo '#define ZRD(a) (zmem[(uint16_t)(a)])'
  echo '#define ZWR(a, v) do { uint16_t a_ = (a); if (a_ >= 0x4000) zmem[a_] = (v); } while (0)'
  sed -e 's/z->bus\.mem_read(z->bus\.ctx, \([^;]*\));/ZRD(\1);/' \
      -e 's/z->bus\.mem_write(z->bus\.ctx, a, v);/ZWR(a, v);/' \
      -e 's/\bz80_\(init\|reset\|step\|int\|nmi\)\b/z80f_\1/g' ../z80.c
} > out/z80_fast.c
grep -c "ZRD\|ZWR" out/z80_fast.c
riscv64-unknown-elf-gcc -O2 -march=$MARCH -mabi=ilp32 -ffreestanding -fno-builtin -Wall \
  -nostdlib -nostartfiles -I$SDK/include -I.. -T $SDK/zxv.ld -Wl,--gc-sections \
  $SDK/crt0.S zxvz80.c ../z80.c out/z80_fast.c -lgcc -o out/zxvz80.elf
riscv64-unknown-elf-objcopy -O binary -j .text -j .rodata -j .data -j .tdata out/zxvz80.elf out/zxvz80.bin
riscv64-unknown-elf-size out/zxvz80.elf
python ../../tools/mkzxv.py out/zxvz80.elf out/zxvz80.bin out/zxvz80.zxv ZXVZ80 1

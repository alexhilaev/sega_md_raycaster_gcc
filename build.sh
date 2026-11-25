#!/bin/sh
# Build from any working directory; pass --run to launch the local BlastEm.
set -eu
cd "$(dirname "$0")"
CC=m68k-linux-gnu-gcc
OBJCOPY=m68k-linux-gnu-objcopy
python3 generate_strips.py
"$CC" -m68000 -O2 -ffreestanding -fno-pic -fno-pie -fomit-frame-pointer \
    -fno-stack-protector -nostdlib -no-pie -Wl,--build-id=none -Wl,-T,rom.ld \
    -o game.elf boot.S caster.c arithmetic.c
"$OBJCOPY" -O binary game.elf game.bin
if [ "${1:-}" = "--run" ]; then
    exec ../blastem/blastem game.bin
fi

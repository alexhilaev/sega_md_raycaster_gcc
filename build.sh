#!/bin/sh
# Build from any working directory; pass --run to launch the local BlastEm.
set -eu
MODE=${1:-}
if [ "$MODE" = "--map" ] || [ "$MODE" = "--svg" ]; then
    [ "$#" -ge 2 ] || { echo 'Usage: build.sh --map map.json | --svg map.svg [compiler options]' >&2; exit 1; }
    MAP_INPUT=$(realpath "$2")
    shift 2
fi
cd "$(dirname "$0")"
CC=m68k-linux-gnu-gcc
OBJCOPY=m68k-linux-gnu-objcopy
python3 generate_strips.py "$MODE"
MAP_DEFINE='-DPORTAL_MAP_HEADER="portals_generated.h"'
if [ "$MODE" = "--map" ] || [ "$MODE" = "--svg" ]; then
    MAP_TMP=$(mktemp -d)
    trap 'rm -f "$MAP_TMP/map.h" "$MAP_TMP/map.json"; rmdir "$MAP_TMP"' EXIT HUP INT TERM
    if [ "$MODE" = "--svg" ]; then
        # Strip SVG-only options while preserving compiler argument boundaries.
        MIN_EDGE=0
        REMAIN=$#
        while [ "$REMAIN" -gt 0 ]; do
            ARG=$1; shift; REMAIN=$((REMAIN - 1))
            case "$ARG" in
                --min-edge)
                    [ "$REMAIN" -gt 0 ] || { echo '--min-edge requires a value' >&2; exit 1; }
                    MIN_EDGE=$1; shift; REMAIN=$((REMAIN - 1)) ;;
                --min-edge=*) MIN_EDGE=${ARG#*=} ;;
                *) set -- "$@" "$ARG" ;;
            esac
        done
        python3 -I import_svg.py "$MAP_INPUT" "$MAP_TMP/map.json" --min-edge "$MIN_EDGE"
        MAP_INPUT="$MAP_TMP/map.json"
    fi
    python3 -I compile_portal_json.py "$MAP_INPUT" "$@" --output "$MAP_TMP/map.h"
    MAP_DEFINE="-DPORTAL_MAP_HEADER=\"$MAP_TMP/map.h\""
else
    python3 generate_portals.py
fi
SOURCE=caster.c
if [ "$MODE" = "--dda" ]; then
    SOURCE=caster_dda_backup.c
fi
"$CC" "$MAP_DEFINE" -m68000 -O2 -ffreestanding -fno-pic -fno-pie -fomit-frame-pointer \
    -fno-stack-protector -nostdlib -no-pie -Wl,--build-id=none -Wl,-T,rom.ld \
    -o game.elf boot.S "$SOURCE" arithmetic.c
"$OBJCOPY" -O binary game.elf game.bin
if [ "${1:-}" = "--run" ]; then
    exec ../blastem/blastem game.bin
fi

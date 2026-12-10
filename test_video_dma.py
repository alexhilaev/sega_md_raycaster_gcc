#!/usr/bin/env python3
"""Build the ROM and verify H-Int DMA timing in BlastEm (requires DISPLAY).

Uses a private PTY: without a terminal BlastEm opens a separate debugger window.
No existing game.bin or map header is replaced. Optional --screenshot writes a
new image of this test's own emulator window after several completed frames.
"""
from pathlib import Path
import argparse
import os
import pty
import re
import select
import signal
import subprocess
import tempfile
import time

base = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--screenshot', type=Path)
args = parser.parse_args()
if args.screenshot and args.screenshot.exists():
    parser.error('Screenshot output must not already exist')
if not os.environ.get('DISPLAY'):
    parser.error('An X11 DISPLAY is required to run BlastEm')


def verify(rom, symbols, region):
    master, slave = pty.openpty()
    process = subprocess.Popen(
        [str(base.parent / 'blastem/blastem'), '-g', '-d', '-r', region, str(rom)],
        stdin=slave, stdout=slave, stderr=slave, start_new_session=True)
    os.close(slave)
    pending = b''
    transcript = bytearray()

    def command(text=None):
        nonlocal pending
        if text is not None:
            os.write(master, (text + '\n').encode())
        deadline = time.monotonic() + 20
        while True:
            # Each prompt is a single '>' after a newline, or immediately after
            # the previous command output. Consume it before the next command.
            marker = pending.find(b'>')
            if marker >= 0:
                result = pending[:marker].decode(errors='replace')
                pending = pending[marker + 1:]
                return result
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([master], [], [], remaining)[0]:
                raise AssertionError('BlastEm debugger timed out\n' + transcript.decode(errors='replace'))
            chunk = os.read(master, 65536)
            if not chunk:
                raise AssertionError('BlastEm exited before the next debugger prompt')
            transcript.extend(chunk)
            pending += chunk

    def word(name):
        address = symbols[name]
        result = command(f'p/x ${address:x}')
        match = re.search(r'\$' + f'{address:x}' + r': ([0-9a-fA-F]+)', result)
        assert match, result
        return int(match[1], 16)

    try:
        command()
        command(f'b {symbols["portal_dma_done"]:x}')
        starts, ends = set(), set()
        for frame in range(1, 17):
            result = command('c')
            assert 'Breakpoint 0 hit' in result, result
            first, last = word('portal_dma_begin_hv') >> 8, word('portal_dma_end_hv') >> 8
            assert first == 176, (region, frame, first)
            assert first < last < 224, (region, frame, first, last)
            assert word('portal_dma_pending') == 0
            assert word('portal_dma_transfers') == frame
            starts.add(first)
            ends.add(last)
        result = command('vr')
        assert '01: 74 | Display enabled' in result, result
        assert 'DMA Length: $0000 words' in result, result
        assert 'Pending: none' in result, result
        assert 'HINT Pending: false' in result, result
        assert word('vblank_ticks') >= 15
        if args.screenshot and region == 'U':
            windows = subprocess.check_output(
                ['xdotool', 'search', '--pid', str(process.pid)], text=True).splitlines()
            assert windows, 'No emulator window found'
            subprocess.run(['import', '-window', windows[0], str(args.screenshot)], check=True)
        print(f'PASS: {region}: 16 DMA transfers, start lines {sorted(starts)}, '
              f'end lines {sorted(ends)}, display restored, no pending DMA/H-Int')
        os.write(master, b'q\n')
        process.wait(timeout=10)
        assert process.returncode == 0
    finally:
        if process.poll() is None:
            os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=10)
        os.close(master)


with tempfile.TemporaryDirectory(prefix='portal-video-test-') as temp:
    folder = Path(temp)
    elf, rom = folder / 'game.elf', folder / 'game.bin'
    subprocess.run([
        'm68k-linux-gnu-gcc', '-m68000', '-O2', '-Werror', '-ffreestanding',
        '-fno-pic', '-fno-pie', '-fomit-frame-pointer', '-fno-stack-protector',
        '-nostdlib', '-no-pie', '-Wl,--build-id=none', '-Wl,-T,' + str(base / 'rom.ld'),
        '-o', str(elf), str(base / 'boot.S'), str(base / 'caster.c'), str(base / 'arithmetic.c')
    ], check=True)
    subprocess.run(['m68k-linux-gnu-objcopy', '-O', 'binary', str(elf), str(rom)], check=True)
    nm = subprocess.check_output(['m68k-linux-gnu-nm', str(elf)], text=True)
    symbols = {name: int(address, 16) for address, kind, name in
               (line.split() for line in nm.splitlines() if len(line.split()) == 3)}
    for region in ('U', 'E'):
        verify(rom, symbols, region)

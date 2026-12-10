#!/usr/bin/env python3
"""Check floor shade boundaries and clipping using the production span splitter."""
from pathlib import Path
import runpy
import subprocess
import tempfile

base = Path(__file__).resolve().parent
setup = runpy.run_path(str(base / 'test_heights.py'))
harness = setup['harness'].replace('color==0x11?1:2', 'color')
harness = harness.replace('paint(out,a,b,2);',
    'for(int y=a;y<=b;y++,pos+=step) paint(out,y,y,tex[pos>>8]);')
main = r'''
int main(void) {
    int checks=0;
    for(int eye=0;eye<=160;eye+=16) {
        int mid=HALF_H/2+eye*137/512,near=HALF_H/2+eye*137/256;
        for(int first=0;first<HALF_H;first++) for(int last=first;last<HALF_H;last++) {
            for(int c=0;c<4;c++) {
            clear_sky_floor();
            portal_draw_floor((u8*)bitmap+c,first,last,mid,near);
            for(int y=0;y<HALF_H;y++) {
                int expected=y<first || y>last?-1:y<mid?floor_dither_far[c&1][y]:y<near?floor_dither_mid[c&1][y]:0x22;
                assert(pixels[c][y]==expected);
                assert(pixels[(c+1)%4][y]==-1);
                checks++;
            }
            }
        }
    }
    printf("PASS: %d floor shade/clipping checks, including elevated floors\n",checks);
}
'''
with tempfile.TemporaryDirectory(prefix='floor-shades-') as tmp:
    path = Path(tmp)
    (path / 'test.c').write_text(harness + setup['setup']['strips'] + setup['source'] + main)
    subprocess.run(['cc', '-std=c99', '-O1', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I', str(base),
                    str(path / 'test.c'), '-lm', '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)

#!/usr/bin/env python3
"""Pixel regression for ground/water transitions through same-height portals."""
from pathlib import Path
import runpy
import subprocess
import tempfile

base=Path(__file__).resolve().parent
setup=runpy.run_path(str(base/'test_heights.py'))
harness=setup['harness'].replace('color==0x11?1:2','color==0x11?1:(color==0xff?3:2)')
source=setup['source']
fixture=setup['fixture']
source=source.replace(fixture,fixture+'\nstatic int water[2];\n#define PORTAL_FLOOR_IS_WATER(sid) water[(sid)]\n')
main=r'''
int main(void) {
    for(int i=0;i<2560;i++)flat_map[i]=0;
    for(int near=0;near<2;near++) for(int far=0;far<2;far++) {
        water[0]=near;water[1]=far;
        render(128,512,0,0);
        int near_h=(1048560/896u*PORTAL_HEIGHT_SCALE)>>20;
        int far_h=(1048560/1920u*PORTAL_HEIGHT_SCALE)>>20;
        int near_floor=HALF_H/2+(((48+near*10)*near_h*43)>>12);
        int far_floor=HALF_H/2+(((48+far*10)*far_h*43)>>12);
        int border_floor=HALF_H/2+(((48+(near && far?10:0))*near_h*43)>>12);
        for(int y=far_floor;y<HALF_H;y++) {
            int expected;
            if(y>=near_floor) expected=near?3:2;
            else if(y>=border_floor) expected=7; // Exposed bank above water.
            else expected=far?3:2;
            assert(pixels[RAYS/2][y]==expected);
        }
        assert(near_floor>=HALF_H/2+((3*near_h*43)>>8));
        assert(portal_floor_level(0)==(near?-10:0));
        assert(portal_can_enter(1,0,6)); // Visual recess does not block movement.
        assert(!portal_overflows);
    }
    puts("PASS: pixel-checked gray/water transitions, all four material combinations");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)
    (p/'test.c').write_text(harness+setup['setup']['strips']+source+main)
    subprocess.run(['cc','-std=c99','-O1','-g','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I',str(base),str(p/'test.c'),
                    '-lm','-o',str(p/'test')],check=True)
    subprocess.run([str(p/'test')],check=True)

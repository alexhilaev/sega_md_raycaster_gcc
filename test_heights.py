#!/usr/bin/env python3
"""Pixel-level original two-room height fixtures using production renderer logic."""
from pathlib import Path
import runpy
import subprocess
import tempfile

base = Path(__file__).resolve().parent
# Reuse hardware shims; also runs the existing broad geometry regression suite.
setup = runpy.run_path(str(base/'test_projected.py'))
source = setup['source']
harness = setup['harness']
a = harness.index('static void clear_sky_floor(')
b = harness.index('#define PORTAL_WALL_HIT',a)
harness = harness[:a]+r'''
#include "wall_palette.h"
static int pixels[RAYS][HALF_H];
static void clear_sky_floor(void) {
    for(int c=0;c<RAYS;c++) for(int y=0;y<HALF_H;y++) pixels[c][y]=-1;
}
static void paint(u8 *out,int a,int b,int color) {
    int offset=out-(u8*)bitmap;
    int c=(offset/32)*4+offset%32;
    assert(c>=0 && c<RAYS);
    for(int y=a;y<=b;y++) {
        assert(y>=0 && y<HALF_H);
        // Portal clipping must never overwrite previously resolved surfaces.
        assert(pixels[c][y]==-1);
        pixels[c][y]=color;
    }
}
static void fill_solid_span(u8 *out,u8 color,int a,int b) { paint(out,a,b,color==0x11?1:2); }
static void draw_span(u8 *out,const u8 *tex,int a,int b,u16 pos,u16 step) {
    assert(a>=0 && b<HALF_H);
    if(tex==floor_dither_mid[0] || tex==floor_dither_mid[1] ||
       tex==floor_dither_far[0] || tex==floor_dither_far[1]) {
        paint(out,a,b,2);
    } else paint(out,a,b,7);
}
static void draw_strip_asm(u8 *out,const u8 *tex,u16 pos,u16 step,u16 h) {
    paint(out,(HALF_H-h)/2,(HALF_H-h)/2+h-1,7);
}
static u8 step_floor_shade(int z) { return 0x22; }
static u8 step_riser_shade(int z,int side) { return 0x88; }
''' + harness[b:]
fixture = r'''
typedef struct { short x0,y0,x1,y1,next; } PortalWall;
typedef struct { u16 first,count; short floor,ceiling; } PortalSector;
static PortalSector portal_sectors[]={{0,4,0,6},{4,4,0,6}};
static const PortalWall portal_walls[]={
 {0,0,64,0,-1},{64,0,64,64,1},{64,64,0,64,-1},{0,64,0,0,-1},
 {64,0,128,0,-1},{128,0,128,64,-1},{128,64,64,64,-1},{64,64,64,0,0}
};
static const short portal_cells[2560]={0};
'''
source = source.replace('#include PORTAL_MAP_HEADER',fixture)
main = r'''
static int project_ref(int level,int eye_floor,int h) {
    // Independent floor division: match the defined fixed-point projection.
    return HALF_H/2+(int)floor((3+eye_floor-level)*h*43.0/256.0);
}
int main(void) {
    for(int i=0;i<2560;i++)flat_map[i]=0;
    int checks=0;
    for(int f0=-2;f0<=2;f0++) for(int c0=f0+4;c0<=f0+8;c0++)
    for(int f1=-3;f1<=4;f1++) for(int c1=f1;c1<=f1+9;c1++) {
        portal_sectors[0].floor=f0; portal_sectors[0].ceiling=c0;
        portal_sectors[1].floor=f1; portal_sectors[1].ceiling=c1;
        render(128,512,0,f0);
        assert(!portal_overflows);
        int near_h=(1048560/896u*PORTAL_HEIGHT_SCALE)>>20;
        int far_h=(1048560/1920u*PORTAL_HEIGHT_SCALE)>>20;
        int near_top=project_ref(c0,f0,near_h);
        int near_bottom=project_ref(f0,f0,near_h);
        int portal_top=project_ref(c1,f0,near_h);
        int portal_bottom=project_ref(f1,f0,near_h);
        int far_top=project_ref(c1,f0,far_h);
        int far_bottom=project_ref(f1,f0,far_h);
        int closed=(c1<c0?c1:c0)<=(f1>f0?f1:f0);
        for(int y=0;y<HALF_H;y++) {
            int expected;
            if(y<near_top)expected=1;
            else if(y>=near_bottom)expected=2;
            else if(closed || y<portal_top || y>=portal_bottom)expected=7;
            else if(y<far_top)expected=1;
            else if(y>=far_bottom)expected=2;
            else expected=7;
            int actual=pixels[RAYS/2][y];
            if(actual!=expected) {
                printf("height mismatch f0=%d c0=%d f1=%d c1=%d y=%d got=%d expected=%d\n",
                       f0,c0,f1,c1,y,actual,expected);
                return 1;
            }
            checks++;
        }
        int high_floor=f1>f0?f1:f0,low_ceiling=c1<c0?c1:c0;
        assert(portal_can_enter(1,f0,c0)==(f1-f0<=1 && low_ceiling-high_floor>=4));
    }
    assert(!portal_can_enter(-1,0,6));
    assert(!portal_can_enter(99,0,6));
    puts("PASS: 2000 height combinations, collision clearance, no portal overdraw");
    printf("PASS: %d center-column pixel comparisons\n",checks);
}
'''
with tempfile.TemporaryDirectory(prefix='portal-height-test-') as tmp:
    path = Path(tmp)
    (path/'test.c').write_text(harness+setup['strips']+source+main)
    subprocess.run(['cc','-std=c99','-O1','-g','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I',str(base),str(path/'test.c'),
                    '-lm','-o',str(path/'test')],check=True)
    subprocess.run([str(path/'test')],check=True)

#!/usr/bin/env python3
"""Run the production span pipeline natively with checked 68000 math shims.
Requires a host C compiler; no emulator or third-party Python dependencies.
"""
from pathlib import Path
import re
import subprocess
import tempfile

base = Path(__file__).resolve().parent
source = (base / 'portal_renderer.h').read_text()
# Replace ONLY hardware instruction wrappers, retaining projection, clipping,
# interpolation, portal traversal and drawing decisions from production.
a = source.index('static u32 portal_mulu(')
b = source.index('/* Clip in camera space', a)
source = source[:a] + '''static u32 portal_mulu(u16 a,u16 b) { return (u32)a*b; }
static u16 portal_divu(u32 n,u16 d) {
    assert(d && n/d<=65535); return n/d;
}
''' + source[b:]
source = source.replace('__asm__ volatile("divu.w %1,%0" : "+d"(qr) : "d"((u16)width) : "cc");',
                        'assert(width && n/width<=65535); qr=(n/width)|((n%width)<<16);')
for register in ('hi','lo'):
    source = source.replace('__asm__ volatile("divu.w %1,%0" : "+d"('+register+') : "d"((u16)width) : "cc");',
        f'assert(width && {register}/width<=65535); {register}=({register}/width)|(({register}%width)<<16);')
assert '__asm__' not in source
# Independent texture-coordinate oracle at real wall angles. Geometry-only
# checks cannot detect a wall whose correct pixels use the wrong texel column.
source = source.replace('                        tex=(inv<1365?',
    '                        if(izstep!=0 || right-left<8)\n'
    '                            assert(texx==(((uz<0?0:(u32)uz)/inv)&63));\n'
    '                        tex=(inv<1365?')
strips = (base / 'strips_generated.h').read_text().split('void draw_strip_asm(', 1)[0]
harness = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <math.h>
typedef uint8_t u8; typedef uint16_t u16;
typedef uint32_t u32; typedef int32_t s32;
#include "viewport.h"
#define MAP_W 64
#define MAP_H 40
#include "assets.h"
#include "doom_map.h"
static u8 flat_map[2560];
static u16 bitmap[COLS*ROWS*16];
static int hits[RAYS];
static s32 muls16(short a,short b) { return (s32)a*b; }
static short divs32_16(s32 n,short d) {
    assert(d && n/d>=-32768 && n/d<=32767); return n/d;
}
static void clear_sky_floor(void) { for(int i=0;i<RAYS;i++) hits[i]=-1; }
static void check_span(u8 *out,int y0,int y1) {
    if(y0<0)y0=0; if(y1>=HALF_H)y1=HALF_H-1;
    for(int y=y0;y<=y1;y++) {
        ptrdiff_t p=out-(u8*)bitmap+(y/8)*COLS*32+(y%8)*4;
        assert(p>=0 && p<(ptrdiff_t)sizeof(bitmap));
    }
}
static void fill_solid_span(u8 *out,u8 color,int a,int b) { check_span(out,a,b); }
static void draw_span(u8 *out,const u8 *tex,int a,int b,u16 pos,u16 step) { check_span(out,a,b); }
static void draw_strip_asm(u8 *out,const u8 *tex,u16 pos,u16 step,u16 h) { check_span(out,(HALF_H-h)/2,(HALF_H-h)/2+h-1); }
static u8 step_floor_shade(int z) { return 0x55; }
static u8 step_riser_shade(int z,int side) { return 0x88; }
#define PORTAL_WALL_HIT(c,w) (hits[c]=(int)((w)-portal_walls))
'''
harness = harness.replace('#include <assert.h>', '#include <assert.h>\n#include <stddef.h>')
main = r'''
int main(void) {
    uint32_t seed=1;
    for(int i=0;i<200000;i++) {
        seed=seed*1664525u+1013904223u;
        int width=1+(seed%(RAYS*256));
        seed=seed*1664525u+1013904223u;
        int distance=seed%(width+1);
        seed=seed*1664525u+1013904223u;
        s32 delta=(s32)(seed&0x7fffffff);
        if(i&1) delta=-delta;
        assert(portal_lerp(delta,distance,width)==(int64_t)delta*distance/width);
    }
    puts("PASS: 200000 wide interpolation arithmetic checks");
    for(int i=0;i<2560;i++) flat_map[i]=doom_map[i/64][i%64];
    int frames=0,checked=0,mismatch=0,missing=0;
    for(int s=0;s<(int)PORTAL_SECTOR_COUNT;s++) {
        const PortalSector *sec=&portal_sectors[s];
        // Area centroid of boundary polygon, robust to split collinear edges.
        double cx=0,cy=0,area=0;
        for(int j=0;j<sec->count;j++) {
            const PortalWall *w=&portal_walls[sec->first+j];
            double a=(double)w->x0*w->y1-(double)w->x1*w->y0;
            area+=a; cx+=(w->x0+w->x1)*a; cy+=(w->y0+w->y1)*a;
        }
        int px=lround(cx/(3*area)*16),py=lround(cy/(3*area)*16);
        for(int angle=0;angle<256;angle+=17) {
            render(px,py,angle,sec->floor); frames++;
            assert(!portal_overflows);
            for(int c=0;c<RAYS;c++) {
                double plane=((c+.5)*2/RAYS-1);
                double rx=sintab[(angle+64)&255]-sintab[angle]*plane;
                double ry=sintab[angle]+sintab[(angle+64)&255]*plane;
                double nearest=1e30,hit_u=0;
                int expected=-1;
                for(int j=0;j<(int)(sizeof(portal_walls)/sizeof(*portal_walls));j++) {
                    const PortalWall *w=&portal_walls[j];
                    if(w->next>=0) continue;
                    short dx=sintab[(angle+64)&255],dy=sintab[angle];
                    short vx0=w->x0*16-px,vy0=w->y0*16-py;
                    short vx1=w->x1*16-px,vy1=w->y1*16-py;
                    double ax=muls16(vx0,-dy)+muls16(vy0,dx);
                    double az=muls16(vx0,dx)+muls16(vy0,dy);
                    double bx=muls16(vx1,-dy)+muls16(vy1,dx);
                    double bz=muls16(vx1,dx)+muls16(vy1,dy);
                    double ex=bx-ax,ez=bz-az;
                    double den=plane*ez-ex;
                    if(den>=0)continue;
                    double t=(ax*ez-az*ex)/den;
                    double u=(ax-az*plane)/den;
                    if(t>0 && u>=0 && u<=1 && t<nearest) {nearest=t;expected=j;hit_u=u;}
                }
                if(hits[c]<0) {
                    if(portal_bottom[c]>=0) { if(missing<12) printf("missing sector=%d angle=%d column=%d expected=%d\n",s,angle,c,expected); missing++; }
                    continue; // Fully floor-occluded columns have no solid hit.
                }
                checked++;
                if(hits[c]!=expected && expected>=0) {
                    const PortalWall *w=&portal_walls[expected];
                    double length=hypot(w->x1-w->x0,w->y1-w->y0)*16;
                    // Integer endpoint projection can shift subpixel corners.
                    if(hit_u*length>24 && (1-hit_u)*length>24) {
                        int edge_tie=0;
                        /* Fixed-point projection rounds to 1/256 column. A
                           nearer occluder's corner may select either side;
                           allow at most 1/128 column of angular ambiguity. */
                        for(int side=-1;side<=1;side+=2) {
                            double p=plane+side*(2.0/RAYS/128.0),near=1e30;
                            int alt=-1;
                            for(int k=0;k<(int)(sizeof(portal_walls)/sizeof(*portal_walls));k++) {
                                const PortalWall *v=&portal_walls[k];
                                if(v->next>=0)continue;
                                double rx=sintab[(angle+64)&255]-sintab[angle]*p;
                                double ry=sintab[angle]+sintab[(angle+64)&255]*p;
                                double ex=(v->x1-v->x0)*16,ey=(v->y1-v->y0)*16;
                                double vx=v->x0*16-px,vy=v->y0*16-py;
                                double den=rx*ey-ry*ex;
                                if(den<=0)continue;
                                double t=(vx*ey-vy*ex)/den,u=(vx*ry-vy*rx)/den;
                                if(t>0 && u>=0 && u<=1 && t<near) {near=t;alt=k;}
                            }
                            if(alt==hits[c])edge_tie=1;
                        }
                        if(!edge_tie) {
                            if(mismatch<8) printf("mismatch sector=%d angle=%d column=%d expected=%d got=%d\n",s,angle,c,expected,hits[c]);
                            mismatch++;
                        }
                    }
                }
            }
        }
    }
    printf("%d frames, %d solid columns checked, %d interior mismatches, %d uncovered columns\n",frames,checked,mismatch,missing);
    return mismatch || missing;
}
'''
with tempfile.TemporaryDirectory(prefix='portal-span-test-') as tmp:
    path = Path(tmp)
    (path / 'test.c').write_text(harness + strips + source + main)
    subprocess.run(['cc', '-std=c99', '-O1', '-g', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I', str(base),
                    str(path / 'test.c'), '-lm', '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)

#!/usr/bin/env python3
"""Execute generated drawing assembly on qemu-m68k and compare every output byte."""
from pathlib import Path
import subprocess
import tempfile

base=Path(__file__).resolve().parent
source=r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
#include "viewport.h"
static u16 bitmap[COLS * ROWS * 16];
#include "strips_generated.h"
#include "wall_palette.h"
static u8 actual[COLS*ROWS*32],expected[COLS*ROWS*32],tex[256];
static unsigned random_state=1;
static unsigned next(void) { random_state=random_state*1664525u+1013904223u; return random_state; }
int main(void) {
    clear_sky_floor();
    for(int y=0;y<HALF_H;y++) for(int c=0;c<RAYS;c++) {
        int dest=(c/4)*32+c%4+(y/8)*COLS*32+(y%8)*4;
        assert(((u8*)bitmap)[dest]==(y<HALF_H/2?0x11:0x22));
    }
    puts("PASS: production background clear, including split horizon tiles");
    for(int i=0;i<256;i++) {
        int row=i&63;if(row>=32)row=63-row;
        tex[i]=row*7;
    }
    // Every expanded sample must equal the old mask-and-fold lookup.
    const u8 *textures[]={packed_texture_0,packed_texture_1,packed_texture_2};
    for(int shade=0;shade<3;shade++) for(int col=0;col<64;col++)
        for(int sample=0;sample<256;sample++) {
            int row=sample&63;if(row>=32)row=63-row;
            assert(textures[shade][col*256+sample]==textures[shade][col*256+row]);
        }
    // The centered fast path still mirrors framebuffer rows explicitly.
    for(int h=1;h<=HALF_H;h++) {
        memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
        int top=(HALF_H-h)/2;
        u16 p=0,step=texture_step[h];
        for(int n=0;n<(h+1)/2;n++,p+=step) {
            u8 value=tex[(p>>8)&31];
            int ys[]={top+n,top+h-1-n};
            for(int j=0;j<2;j++) {
                int dest=(ys[j]/8)*COLS*32+(ys[j]%8)*4;
                expected[dest]=value;
            }
        }
        draw_strip_asm(actual,tex,0,step,h);
        assert(!memcmp(actual,expected,sizeof(actual)));
    }
    puts("PASS: expanded texture periods and 104 centered assembly strips");
    for(int first=0;first<HALF_H;first++) for(int last=first;last<HALF_H;last++) {
        int c=next()%RAYS,offset=(c/4)*32+c%4;
        u16 pos=next(),step=next(),p=pos;
        memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
        for(int y=first;y<=last;y++) {
            int row=(p>>8)&63;if(row>=32)row=63-row;
            int dest=offset+(y/8)*COLS*32+(y%8)*4;
            expected[dest]=tex[row];p+=step;
        }
        draw_span_asm(actual+offset,tex,pos,step,first,last-first);
        assert(!memcmp(actual,expected,sizeof(actual)));
        memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
        for(int y=first;y<=last;y++) {
            int dest=offset+(y/8)*COLS*32+(y%8)*4;
            expected[dest]=0x77;
        }
        fill_span_asm(actual+offset,0x77,first,last-first);
        assert(!memcmp(actual,expected,sizeof(actual)));
    }
    // Check the real dither data through the production assembly sampler.
    const u8 *patterns[]={floor_dither_mid[0],floor_dither_mid[1],floor_dither_far[0],floor_dither_far[1]};
    for(int pattern=0;pattern<4;pattern++)
    for(int first=0;first<HALF_H;first++) for(int last=first;last<HALF_H;last++) {
        int c=next()%RAYS,offset=(c/4)*32+c%4;
        memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
        for(int y=first;y<=last;y++) {
            int dest=offset+(y/8)*COLS*32+(y%8)*4;
            expected[dest]=patterns[pattern][y];
        }
        draw_span_asm(actual+offset,patterns[pattern],first*256,256,first,last-first);
        assert(!memcmp(actual,expected,sizeof(actual)));
    }
    puts("PASS: 21840 dithered assembly spans, full-buffer comparisons");
    puts("PASS: 5460 textured + 5460 solid assembly spans, full-buffer comparisons");
    return 0;
}
'''
caster=(base/'caster.c').read_text()
wrappers=caster[caster.index('static void draw_span('):caster.index('static u8 flat_map[')]
clear=caster[caster.index('static void clear_sky_floor('):caster.index('static void draw_span(')]
source=source.replace('static u8 actual[',clear+wrappers+'\nstatic u8 actual[')
extra=r'''
    // Compare the production wrappers, including clipping and background skips.
    for(int trial=0;trial<4000;trial++) {
        for(int y=0;y<HALF_H;y++) for(int c=0;c<RAYS;c++) {
            int dest=(c/4)*32+c%4+(y/8)*COLS*32+(y%8)*4;
            actual[dest]=expected[dest]=y<HALF_H/2?0x11:0x22;
        }
        int c=next()%RAYS,offset=(c/4)*32+c%4;
        int first=(int)(next()%(HALF_H+18))-9,last=first+next()%(HALF_H+18);
        u8 color=(u8[]){0x11,0x22,0x33,0x55}[next()%4];
        for(int y=first<0?0:first;y<=last && y<HALF_H;y++) {
            int dest=offset+(y/8)*COLS*32+(y%8)*4;
            expected[dest]=color;
        }
        fill_solid_span(actual+offset,color,first,last);
        assert(!memcmp(actual,expected,sizeof(actual)));
        memset(actual,0xa5,sizeof(actual));memset(expected,0xa5,sizeof(expected));
        u16 pos=next(),step=next(),p=pos;
        for(int y=first;y<=last;y++,p+=step) if(y>=0 && y<HALF_H) {
            int row=(p>>8)&63;if(row>=32)row=63-row;
            int dest=offset+(y/8)*COLS*32+(y%8)*4;
            expected[dest]=tex[row];
        }
        draw_span(actual+offset,tex,first,last,pos,step);
        assert(!memcmp(actual,expected,sizeof(actual)));
    }
    puts("PASS: 4000 clipped production wrappers and background-fill skips");
'''
source=source.replace('    return 0;\n}',extra+'    return 0;\n}')
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)
    (p/'test.c').write_text(source)
    subprocess.run(['m68k-linux-gnu-gcc','-m68000','-static','-O2','-I',str(base),
                    str(p/'test.c'),'-o',str(p/'test')],check=True)
    # System libc targets a later m68k CPU; the drawing object itself is built
    # with -m68000. Let QEMU run libc startup on its default m68k CPU.
    subprocess.run(['qemu-m68k',str(p/'test')],check=True)

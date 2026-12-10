#!/usr/bin/env python3
"""Exercise the production texture-column calculation with native math shims."""
from pathlib import Path
import subprocess
import tempfile

base = Path(__file__).resolve().parent
source = (base / 'portal_renderer.h').read_text()
start = source.index('                        u16 texx;')
end = source.index('                        tex=(inv<1365?', start)
column = source[start:end]
harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
static int divides;
static u16 portal_divu(u32 n,u16 d) {
    assert(d && n/d<=65535);
    divides++;
    return n/d;
}
static void check(int left,int length,int first_u,int du,int first_inv,int dinv,int hidden) {
    int right=left+length,tex_end=-1;
    u16 tex_endpoint=0;
    s32 tex_u=0,tex_step=0;
    s32 iz=first_inv*256,izstep=dinv*256;
    s32 uz=first_u*first_inv;
    // Constant depth gives an exactly affine u; varying depth tests perspective.
    s32 uzstep=du*first_inv;
    int visible=0,previous=-1;
    int affine=length>=8 && !dinv;
    divides=0;
    for(int c=left;c<right;c++,iz+=izstep,uz+=uzstep,tex_u+=tex_step) {
        u16 inv=(iz+128)>>8;
        assert(inv);
        if(hidden && ((c-left)%7<3 || (c-left)%11==5)) continue;
        visible++;
        int old_end=tex_end;
        int exact=(uz<0?0:(u32)uz)/inv;
        /* PRODUCTION_COLUMN */
        if(!affine || c>=old_end) assert(texx==(exact&63));
        if(!dinv) {
            // Includes descending coordinates, texture wrap, and the zero clamp.
            // When the span crosses zero, linear interpolation of clamped
            // anchors differs only inside the four-column crossing block.
            if(uz>=0 && uz+uzstep*4>=0) assert(texx==(exact&63));
        }
        if(affine) {
            assert(tex_end>=c && tex_end<right);
            assert(tex_end-c<=4);
            assert(tex_u>=0 && tex_u<=65535*256);
            // Positive affine ratios are monotone, as must be the samples.
            if(uz>=0 && previous>=0) {
                int direction=(int64_t)uzstep*first_inv-(int64_t)(first_u*first_inv)*dinv>0?1:-1;
                if(direction>0) assert((tex_u>>8)>=previous);
                else assert((tex_u>>8)<=previous);
            }
            previous=tex_u>>8;
        }
    }
    if(!affine) assert(divides==visible);
    else if(!hidden) {
        // Four-column blocks share endpoints; only the tail needs shorter blocks.
        assert(divides<=1+(length-1)/4+3);
        assert(divides<length);
    }
}
int main(void) {
    for(int length=1;length<=112;length++) {
        for(int hidden=0;hidden<=1;hidden++) {
            check(0,length,60,3,1024,0,hidden);
            check(13,length,4000,-5,65535,0,hidden);
            check(7,length,20,-3,32,0,hidden);
            check(3,length,1000,0,65535,-500,hidden);
            check(5,length,4000,100,32,511,hidden);
        }
    }
    // Grazing walls: old four-column perspective chords smear many texels.
    check(0,8,3000,-60,225,62,0);
    check(0,8,3000,-60,225,62,1);
    uint32_t seed=1;
    for(int trial=0;trial<10000;trial++) {
        seed=seed*1664525u+1013904223u;
        int length=8+seed%73,first_inv=32+(seed>>8)%2000;
        seed=seed*1664525u+1013904223u;
        int dinv=1+seed%750,first_u=(seed>>12)%4001;
        seed=seed*1664525u+1013904223u;
        check(0,length,first_u,(int)(seed%101)-50,first_inv,dinv,trial&1);
    }
    puts("PASS: 1120 texture spans + 10002 grazing/perspective regressions, exact per-column oracle");
}
'''.replace('/* PRODUCTION_COLUMN */', column)
with tempfile.TemporaryDirectory(prefix='portal-texture-test-') as tmp:
    path = Path(tmp)
    (path / 'test.c').write_text(harness)
    subprocess.run(['cc', '-std=c99', '-O1', '-g', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', str(path / 'test.c'),
                    '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)

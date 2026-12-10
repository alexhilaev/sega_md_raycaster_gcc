#!/usr/bin/env python3
"""Check world-space wall UV orientation, including nearly vertical SVG edges."""
from pathlib import Path
import runpy
import subprocess
import tempfile

base = Path(__file__).resolve().parent
setup = runpy.run_path(str(base / 'test_projected.py'))
harness = setup['harness']
harness = harness.replace('static int hits[RAYS];',
    'static int hits[RAYS], tex_columns[RAYS];\nstatic void capture_texture(u8 *,const u8 *);')
harness = harness.replace('u16 pos,u16 step) { check_span(out,a,b); }',
    'u16 pos,u16 step) { check_span(out,a,b); capture_texture(out,tex); }')
harness = harness.replace('{ check_span(out,(HALF_H-h)/2,(HALF_H-h)/2+h-1); }',
    '{ check_span(out,(HALF_H-h)/2,(HALF_H-h)/2+h-1); capture_texture(out,tex); }')
fixture = r'''
#define PORTAL_VECTOR_MAP 1
typedef struct { short x0,y0,x1,y1,next; } PortalWall;
typedef struct { u16 first,count; short floor,ceiling; } PortalSector;
static const PortalSector portal_sectors[]={{0,4,0,6}};
static PortalWall portal_walls[]={
 {0,0,64,0,-1},{64,0,65,64,-1},{65,64,0,64,-1},{0,64,0,0,-1}
};
'''
source = setup['source'].replace('#include PORTAL_MAP_HEADER', fixture)
capture = r'''
static void capture_texture(u8 *out,const u8 *tex) {
    const u8 *textures[]={packed_texture_0,packed_texture_1,packed_texture_2};
    int offset=out-(u8*)bitmap,c=(offset/32)*4+offset%32;
    for(int shade=0;shade<3;shade++) {
        uintptr_t p=(uintptr_t)tex,start=(uintptr_t)textures[shade];
        if(p>=start && p<start+sizeof(packed_texture_0)) {
            assert((p-start)%256==0);
            tex_columns[c]=(p-start)/256;
        }
    }
}
'''
main = r'''
int main(void) {
    for(int tilt=-4;tilt<=4;tilt++) {
        portal_walls[1].x1=portal_walls[2].x0=64+tilt;
        for(int c=0;c<RAYS;c++)tex_columns[c]=-1;
        render(128,512,0,0);
        assert(!portal_overflows);
        int seen[64]={0},unique=0,columns=0;
        for(int c=0;c<RAYS;c++) if(hits[c]==1) {
            assert(tex_columns[c]>=0);
            seen[tex_columns[c]]=1;
            columns++;
        }
        for(int u=0;u<64;u++)unique+=seen[u];
        // This face covers around 45 screen columns and several texture
        // repeats. Mapping its tiny X delta collapses it into a few columns.
        if(columns<36 || unique<24) {
            printf("UV collapsed: tilt=%d columns=%d distinct_texels=%d\n",tilt,columns,unique);
            return 1;
        }
        for(int c=0;c<RAYS;c++) if(hits[c]==1) {
            double plane=(c+.5)*2.0/RAYS-1;
            // East wall: x = 1024 + tilt*y/64, independent ray/line oracle.
            double distance=(896+tilt*512.0/64)/(1-tilt*plane/64);
            double world_y=512+distance*plane;
            int expected=((int)floor(world_y/4))&63;
            int error=(tex_columns[c]-expected)&63;
            if(error>32)error=64-error;
            // Integer camera clipping/reciprocal depth can round a boundary.
            if(error>2) {
                printf("UV phase mismatch: tilt=%d column=%d got=%d expected=%d\n",tilt,c,tex_columns[c],expected);
                return 1;
            }
        }
    }
    puts("PASS: nine near-vertical wall slopes preserve UV density and world-space phase");
}
'''
with tempfile.TemporaryDirectory(prefix='wall-uv-test-') as temp:
    folder = Path(temp)
    (folder/'test.c').write_text(harness+setup['strips']+capture+source+main)
    subprocess.run(['cc','-std=c99','-O1','-fsanitize=undefined',
                    '-fno-sanitize-recover=all','-I',str(base),
                    str(folder/'test.c'),'-lm','-o',str(folder/'test')],check=True)
    subprocess.run([str(folder/'test')],check=True)

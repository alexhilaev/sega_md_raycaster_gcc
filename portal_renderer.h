/* Projected wall spans with convex-sector portal windows.
   Original implementation: no per-column ray/edge intersection searches. */
#include "wall_palette.h"
#ifndef PORTAL_MAP_HEADER
#define PORTAL_MAP_HEADER "portals_generated.h"
#endif
#include PORTAL_MAP_HEADER
#ifndef PORTAL_WALL_HIT
#define PORTAL_WALL_HIT(column, wall) ((void)0)
#endif
#ifndef PORTAL_FLOOR_IS_WATER
#define PORTAL_FLOOR_IS_WATER(sid) 0
#endif
#define PORTAL_SECTOR_COUNT (sizeof(portal_sectors)/sizeof(portal_sectors[0]))
#define PORTAL_STACK_SIZE (RAYS * 4)
typedef struct { short sector,left,right; } PortalWindow;
static PortalWindow portal_stack[PORTAL_STACK_SIZE];
/* Union gives aligned, alias-safe longword access. The final word may contain
   padding: clear it too, without writing beyond the allocated object. */
static union {
    u8 bytes[PORTAL_SECTOR_COUNT][(RAYS+7)/8];
    u32 words[(PORTAL_SECTOR_COUNT*((RAYS+7)/8)+3)/4];
} portal_seen_storage;
#define portal_seen (portal_seen_storage.bytes)
static signed char portal_bottom[RAYS];
static signed char portal_top[RAYS];
/* Diagnostics available to an emulator debugger. Never silently overwrite work. */
static volatile u16 portal_overflows;
static volatile u16 portal_spans;

typedef struct { short x,z,u; } PortalPoint;

static int portal_sector_at_uncached(int px,int py) {
#ifdef PORTAL_VECTOR_MAP
    int sid;
    for(sid=0;sid<(int)PORTAL_SECTOR_COUNT;sid++) {
        const PortalSector *s=&portal_sectors[sid];
        int i,inside=1;
        for(i=0;i<s->count;i++) {
            const PortalWall *w=&portal_walls[s->first+i];
            if(muls16(w->x1-w->x0,py-w->y0*16)-
               muls16(w->y1-w->y0,px-w->x0*16)<0) { inside=0; break; }
        }
        if(inside) return sid;
    }
    return -1;
#else
    int x=px>>8,y=py>>8,sid;
    u8 tile;
    if(x<0 || x>=MAP_W || y<0 || y>=MAP_H) return -1;
    sid=portal_cells[y*MAP_W+x];
    tile=flat_map[y*MAP_W+x];
    if(tile==TILE_DIAG_NE && (px&255)+(py&255)>256) sid++;
    if(tile==TILE_DIAG_NW && (py&255)>(px&255)) sid++;
    return sid;
#endif
}

/* Geometry is immutable: repeated queries at identical coordinates have the
   same answer, including shared edges and out-of-map positions. BSS-safe state. */
static int portal_sector_at(int px,int py) {
    static int valid,last_x,last_y,last_sector;
    if(valid && px==last_x && py==last_y) return last_sector;
    last_sector=portal_sector_at_uncached(px,py);
    last_x=px; last_y=py; valid=1;
    return last_sector;
}

static u32 portal_mulu(u16 a,u16 b) {
    u32 p=a;
    __asm__ volatile("mulu.w %1,%0" : "+d"(p) : "d"(b) : "cc");
    return p;
}
static u16 portal_divu(u32 n,u16 d) {
    __asm__ volatile("divu.w %1,%0" : "+d"(n) : "d"(d) : "cc");
    return (u16)n;
}
/* Clip in camera space before projection, bounding every DIVS quotient.
   Plane 0: near z>=16; plane 1/2: -z<=x<=z (90 degree FOV). */
static int portal_clip(PortalPoint *a,PortalPoint *b,int plane) {
    short da=plane==0?a->z-16:plane==1?a->z+a->x:a->z-a->x;
    short db=plane==0?b->z-16:plane==1?b->z+b->x:b->z-b->x;
    PortalPoint *p;
    short t;
    if(da<0 && db<0) return 0;
    if(da>=0 && db>=0) return 1;
    t=divs32_16((s32)da*4096,(short)(da-db));
    p=da<0?a:b;
    /* Compute all components before writing through the endpoint pointer. */
    {
        short x=a->x+(muls16(b->x-a->x,t)>>12);
        short z=a->z+(muls16(b->z-a->z,t)>>12);
        short u=a->u+(muls16(b->u-a->u,t)>>12);
        if(plane==0) z=16;
        else if(plane==1) x=-z;
        else x=z;
        p->x=x; p->z=z; p->u=u;
    }
    return 1;
}

/* Overflow-safe setup interpolation. The remainder product is bounded by
   the viewport width in 8-bit subpixel units. */
static s32 portal_lerp(s32 delta,int distance,int width) {
    u32 n=delta<0?0UL-(u32)delta:(u32)delta;
    u32 qr=n;
    s32 result;
    if(n>=portal_mulu((u16)width,65535)) {
        u32 hi=n>>16,lo;
        __asm__ volatile("divu.w %1,%0" : "+d"(hi) : "d"((u16)width) : "cc");
        lo=(hi&0xffff0000UL)|(n&65535);
        __asm__ volatile("divu.w %1,%0" : "+d"(lo) : "d"((u16)width) : "cc");
        result=(portal_mulu((u16)hi,(u16)distance)<<16)+
               portal_mulu((u16)lo,(u16)distance)+
               portal_divu(portal_mulu((u16)(lo>>16),(u16)distance),(u16)width);
        return delta<0?-result:result;
    }
    __asm__ volatile("divu.w %1,%0" : "+d"(qr) : "d"((u16)width) : "cc");
    result=portal_mulu((u16)qr,(u16)distance)+
           portal_divu(portal_mulu((u16)(qr>>16),(u16)distance),(u16)width);
    return delta<0?-result:result;
}

static int portal_project(s32 x,s32 z) {
    /* Scale both coordinates together: DIVS needs a signed 16-bit divisor.
       Keep MULS.W: the equivalent long shifts cost more on the 68000. */
    while(z>32767) { x>>=1; z>>=1; }
    return RAYS*128+divs32_16(muls16((short)x,RAYS*128),(short)z);
}

/* Six height units make one normal wall; eye is three above the floor.
   Map compiler bounds heights to [-32,32], keeping native products safe. */
#define PORTAL_BODY_HEIGHT 4
static int portal_height_y(int h,int player_z,int level) {
    return HALF_H/2+((muls16(3+player_z-level,h)*43)>>8);
}

/* Render-only water recess: 10/16 of a unit, about 1/10 of a six-unit wall.
   Keep movement/collision floors in the map's original integer units. */
static int portal_floor_level(int sid) {
    return portal_sectors[sid].floor*16-(PORTAL_FLOOR_IS_WATER(sid)?10:0);
}
static int portal_floor_y(int h,int player_z,int level) {
    return HALF_H/2+((muls16((3+player_z)*16-level,h)*43)>>12);
}

/* Dry floors fade with depth, not with the distance to the wall behind them.
   For a horizontal plane, depth is proportional to eye-height / (y-horizon).
   Thresholds approximate depths 512 and 1024 without per-pixel division.
   Increasing the shifts moves the bright part nearer to the camera. */
/* Pattern phase uses absolute screen coordinates, including clipped portals.
   The existing unrolled sampler reads precomputed bytes; no pixel-time Bayer
   calculation, division or brightness branch. Each logical row is one physical scanline. */
static void portal_dither_floor(u8 *out,const unsigned char pattern[2][256],int first,int last) {
    if(first<=last)
        draw_span(out,pattern[(unsigned long)out&1],first,last,(u16)(first<<8),256);
}

static void portal_draw_floor(u8 *out,int first,int last,int mid_y,int near_y) {
    int end;
    if(first<mid_y) {
        end=last<mid_y-1?last:mid_y-1;
        portal_dither_floor(out,floor_dither_far,first,end);
        first=end+1;
    }
    if(first<=last && first<near_y) {
        end=last<near_y-1?last:near_y-1;
        portal_dither_floor(out,floor_dither_mid,first,end);
        first=end+1;
    }
    if(first<=last) fill_solid_span(out,0x22,first,last);
}

static int portal_can_enter(int sid,int current_floor,int current_ceiling) {
    int floor,ceiling;
    if(sid<0 || sid>=(int)PORTAL_SECTOR_COUNT) return 0;
    floor=portal_sectors[sid].floor;
    ceiling=portal_sectors[sid].ceiling;
    if(floor-current_floor>1) return 0;
    if(floor<current_floor) floor=current_floor;
    if(ceiling>current_ceiling) ceiling=current_ceiling;
    return ceiling-floor>=PORTAL_BODY_HEIGHT;
}

#ifdef PORTAL_VECTOR_MAP
/* Conservative circular wall clearance. Movement is <=16 units/update versus
   a 64-unit radius, so a solid boundary cannot be tunneled through. */
static int portal_vector_blocked(int px,int py,int floor,int ceiling) {
    int sid=portal_sector_at(px,py),i;
    if(!portal_can_enter(sid,floor,ceiling)) return 1;
    for(i=0;i<(int)(sizeof(portal_walls)/sizeof(portal_walls[0]));i++) {
        const PortalWall *w=&portal_walls[i];
        s32 dx=(w->x1-w->x0)*16,dy=(w->y1-w->y0)*16;
        s32 x=px-w->x0*16,y=py-w->y0*16;
        s32 dot=x*dx+y*dy,len=dx*dx+dy*dy;
        s32 ax=dx<0?-dx:dx,ay=dy<0?-dy:dy;
        s32 distance=x*dy-y*dx,extent;
        if(w->next>=0 && portal_can_enter(w->next,floor,ceiling)) continue;
        if(dot<=0) { if(x*x+y*y<4096) return 1; continue; }
        if(dot>=len) { x-=dx; y-=dy; if(x*x+y*y<4096) return 1; continue; }
        if(distance<0) distance=-distance;
        extent=ax>ay?ax+(ay+1)/2:ay+(ax+1)/2;
        if(distance<64*extent) return 1;
    }
    return 0;
}
#endif

/* Texture coordinates stay anchored to the unclipped wall, including when a
   nearer portal removes the top of it. Each 256-byte texture column contains
   four mirrored 64-row periods, indexed by the high byte of the Q8 position. */
static inline __attribute__((always_inline)) void portal_draw_wall(u8 *out,const u8 *tex,int y0,int y1,int top,int bottom) {
    int height=y1-y0+1,first=y0,last=y1;
    u16 step,pos;
    if(height<=0) return;
    if(first<top) first=top;
    if(last>bottom) last=bottom;
    if(first>last) return;
    if(height<=HALF_H && y0==(HALF_H-height)/2 && first==y0 && last==y1) {
        draw_strip_asm(out,tex,0,texture_step[height],height);
        return;
    }
    step=height<(int)(sizeof(texture_step)/sizeof(texture_step[0]))?
         texture_step[height]:portal_divu(16384,(u16)height);
    pos=portal_mulu((u16)(first-y0),step);
    draw_span(out,tex,first,last,pos,step);
}

static void render(int px,int py,int angle,int player_z) {
    short dx=sintab[(angle+64)&255],dy=sintab[angle&255];
    int initial=portal_sector_at(px,py), count=0,c,s;
    clear_sky_floor();
    portal_spans=0;
    if(initial<0) return;
    for(s=0;s<(int)(sizeof(portal_seen_storage.words)/sizeof(u32));s++)
        portal_seen_storage.words[s]=0;
    /* GCC already emits paired MOVE.L/CLR.L stores.
       Keep byte declarations: no pointer punning or alignment assumptions. */
    for(c=0;c<RAYS;c++) { portal_bottom[c]=HALF_H-1; portal_top[c]=0; }
    portal_stack[count++]=(PortalWindow){initial,0,RAYS};
#ifdef PORTAL_VECTOR_MAP
    /* At an exact shared edge the zero-depth portal is near-clipped. Seed all
       incident rooms so each side of the camera plane can resolve its rays. */
    {
        const PortalSector *room=&portal_sectors[initial];
        int i,boundary=0;
        for(i=0;i<room->count;i++) {
            const PortalWall *w=&portal_walls[room->first+i];
            if(w->next>=0 && muls16(w->x1-w->x0,py-w->y0*16)==
                            muls16(w->y1-w->y0,px-w->x0*16)) boundary=1;
        }
        if(boundary) for(s=0;s<(int)PORTAL_SECTOR_COUNT;s++) {
            const PortalSector *other=&portal_sectors[s];
            int inside=1;
            if(s==initial) continue;
            for(i=0;i<other->count;i++) {
                const PortalWall *w=&portal_walls[other->first+i];
                if(muls16(w->x1-w->x0,py-w->y0*16)-
                   muls16(w->y1-w->y0,px-w->x0*16)<0) { inside=0; break; }
            }
            if(inside && other->ceiling-other->floor>=PORTAL_BODY_HEIGHT) {
                if(count<PORTAL_STACK_SIZE) portal_stack[count++]=(PortalWindow){s,0,RAYS};
                else portal_overflows++;
            }
        }
    }
#endif
    while(count) {
        PortalWindow window=portal_stack[--count];
        const PortalSector *sector=&portal_sectors[window.sector];
        int sector_floor=portal_floor_level(window.sector);
        int floor_eye=(3+player_z)*16-sector_floor;
        int floor_mid_y,floor_near_y;
        int wi;
        if(floor_eye<0) floor_eye=0;
        floor_mid_y=HALF_H/2+((floor_eye*137)>>9);
        floor_near_y=HALF_H/2+((floor_eye*137)>>8);
        /* A queued window may have been closed by a nearer branch since it
           was pushed. Do not transform the sector's walls again in that case. */
        for(c=window.left;c<window.right;c++)
            if(portal_bottom[c]>=portal_top[c] &&
               !(portal_seen[window.sector][c>>3]&(1u<<(c&7)))) break;
        if(c==window.right) continue;
        /* Each angular window follows exactly one convex-sector exit per
           column. Already visited columns cannot reopen through a cycle. */
        for(wi=0;wi<sector->count;wi++) {
            const PortalWall *w=&portal_walls[sector->first+wi];
            short ex=w->x1-w->x0,ey=w->y1-w->y0;
            short vx=w->x0*16-px,vy=w->y0*16-py;
            PortalPoint a,b;
            int x0,x1,left,right,width,run=-1;
            int last_h=-1,cached_floor_y=0,cached_ceiling_y=0;
            int textured=w->next<0 || sector->ceiling<=sector->floor ||
                          (w->next>=0 && portal_floor_level(w->next)>sector_floor) ||
                          portal_sectors[w->next].ceiling<sector->ceiling;
            u16 iz0,iz1;
            s32 iz,izstep,uz,uzstep,uz0,uz1;
            s32 tex_u=0,tex_step=0;
            int tex_end=-1;
            u16 tex_endpoint=0;
            short wx0=w->x0*16-px,wy0=w->y0*16-py;
            short wx1=w->x1*16-px,wy1=w->y1*16-py;
            s32 ax,az,bx,bz;
            int exact0=-1,exact1=-1;
            if(muls16(vx,ey)-muls16(vy,ex)<0) continue;
            ax=muls16(wx0,-dy)+muls16(wy0,dx);
            az=muls16(wx0,dx)+muls16(wy0,dy);
            bx=muls16(wx1,-dy)+muls16(wy1,dx);
            bz=muls16(wx1,dx)+muls16(wy1,dy);
            /* Reject outside the whole FOV before any endpoint divisions. */
            if((az<4096 && bz<4096) || (ax < -az && bx < -bz) ||
               (ax>az && bx>bz)) continue;
            a.x=ax>>8; a.z=az>>8;
            b.x=bx>>8; b.z=bz>>8;
            /* Conservative portal-window frustum. Two columns of slack cover
               fixed-point clipping/projection roundoff at shared corners. */
            {
                short lp=(window.left-2)*256-RAYS*128;
                short rp=(window.right+2)*256-RAYS*128;
                s32 sa=muls16(a.x,RAYS*128),sb=muls16(b.x,RAYS*128);
                if((sa<muls16(a.z,lp) && sb<muls16(b.z,lp)) ||
                   (sa>muls16(a.z,rp) && sb>muls16(b.z,rp))) continue;
            }
            if(az>=4096 && ax>=-az && ax<=az) exact0=portal_project(ax,az);
            if(bz>=4096 && bx>=-bz && bx<=bz) exact1=portal_project(bx,bz);
            /* Use the dominant wall axis, not merely a nonzero X delta:
               nearly vertical vector edges must retain their UV density.
               World coordinates keep phase stable across collinear edges. */
            if((ex<0?-ex:ex)>=(ey<0?-ey:ey)) {
                a.u=w->x0*4;
                b.u=w->x1*4;
            } else {
                a.u=w->y0*4;
                b.u=w->y1*4;
            }
            if(!portal_clip(&a,&b,0) || !portal_clip(&a,&b,1) || !portal_clip(&a,&b,2)) continue;
            x0=exact0>=0?exact0:RAYS*128+divs32_16(muls16(a.x,RAYS*128),a.z);
            x1=exact1>=0?exact1:RAYS*128+divs32_16(muls16(b.x,RAYS*128),b.z);
            if(x0>x1) { PortalPoint p=a; int x=x0; a=b; b=p; x0=x1; x1=x; }
            width=x1-x0;
            if(width<=0) continue;
            /* Half-open coverage evaluated at column centers, avoiding double
               processing of adjacent walls and portal T-junctions. */
            left=(x0+127)>>8; right=(x1+127)>>8;
            if(left<window.left) left=window.left;
            if(right>window.right) right=window.right;
            if(left>=right) continue;
            /* Same-level open space needs only a horizontal visibility window:
               no reciprocal, texture interpolation or vertical projection. */
            if(w->next>=0 && sector->floor==portal_sectors[w->next].floor &&
               sector->ceiling==portal_sectors[w->next].ceiling &&
               PORTAL_FLOOR_IS_WATER(window.sector)==PORTAL_FLOOR_IS_WATER(w->next) &&
               sector->floor<=player_z+3 && sector->ceiling>=player_z+3) {
                for(c=left;c<right;c++) {
                    u8 mask=1u<<(c&7);
                    int open=portal_bottom[c]>=portal_top[c] && !(portal_seen[window.sector][c>>3]&mask);
                    if(open) portal_seen[window.sector][c>>3]|=mask;
                    if(open && run<0) run=c;
                    if(run>=0 && (!open || c==right-1)) {
                        if(count<PORTAL_STACK_SIZE)
                            portal_stack[count++]=(PortalWindow){w->next,run,open?c+1:c};
                        else portal_overflows++;
                        run=-1;
                    }
                }
                continue;
            }
            iz0=portal_divu(1048560,a.z); iz1=portal_divu(1048560,b.z);
            uz0=uz1=0;
            if(textured) { uz0=portal_mulu(a.u,iz0); uz1=portal_mulu(b.u,iz1); }
            /* Interpolate 1/z and u/z, NOT affine texture coordinates.
               General software divides occur only at wall setup. */
            iz=(s32)iz0*256+portal_lerp(((s32)iz1-iz0)*256,left*256+128-x0,width);
            uz=textured?uz0+portal_lerp(uz1-uz0,left*256+128-x0,width):0;
            izstep=uzstep=0;
            if(right-left>1) {
                izstep=portal_lerp(((s32)iz1-iz0)*256,256,width);
                if(textured) uzstep=portal_lerp(uz1-uz0,256,width);
            }
            portal_spans++;
            for(c=left;c<right;c++,iz+=izstep,uz+=uzstep,tex_u+=tex_step) {
                int bottom=portal_bottom[c],top=portal_top[c],h,floor_y,ceiling_y;
                u16 inv=(iz+128)>>8;
                u8 mask=1u<<(c&7);
                u8 *out=(u8 *)bitmap+((unsigned)c>>2)*32+(c&3);
                int open=0;
                if(bottom<top || (portal_seen[window.sector][c>>3]&mask)) goto next_column;
                portal_seen[window.sector][c>>3]|=mask;
                if(!inv) inv=1;
                h=portal_mulu(inv,PORTAL_HEIGHT_SCALE)>>20;
                if(h<1) h=1;
                if(h>PORTAL_MAX_HEIGHT) h=PORTAL_MAX_HEIGHT;
                if(h==last_h) {
                    floor_y=cached_floor_y; ceiling_y=cached_ceiling_y;
                } else if(sector->floor==player_z && sector->ceiling==player_z+6 &&
                          !PORTAL_FLOOR_IS_WATER(window.sector)) {
                    /* Common six-unit room: project symmetric +/-3 heights
                       with shifts/adds, preserving negative floor rounding. */
                    int projected=(h<<7)+h;
                    floor_y=HALF_H/2+(projected>>8);
                    ceiling_y=HALF_H/2-((projected+255)>>8);
                } else {
                    floor_y=portal_floor_y(h,player_z,sector_floor);
                    ceiling_y=portal_height_y(h,player_z,sector->ceiling);
                }
                last_h=h; cached_floor_y=floor_y; cached_ceiling_y=ceiling_y;
                if(floor_y<=bottom) {
                    int first=floor_y<top?top:floor_y;
                    if(PORTAL_FLOOR_IS_WATER(window.sector))
                        fill_solid_span(out,0xff,first,bottom);
                    else portal_draw_floor(out,first,bottom,floor_mid_y,floor_near_y);
                    bottom=floor_y-1;
                }
                if(ceiling_y>top) {
                    int last=ceiling_y-1>bottom?bottom:ceiling_y-1;
                    fill_solid_span(out,0x11,top,last);
                    top=ceiling_y;
                }
                if(bottom<top) { portal_bottom[c]=-1; goto next_column; }
                {
                    int nf=w->next<0?sector_floor:portal_floor_level(w->next);
                    int nc=w->next<0?sector->ceiling:portal_sectors[w->next].ceiling;
                    int opening_floor=nf>sector_floor?nf:sector_floor;
                    int opening_ceiling=nc<sector->ceiling?nc:sector->ceiling;
                    const u8 *tex=0;
                    if(textured) {
                        u16 texx;
                        if(right-left<8 || izstep!=0) {
                            /* u/z divided by varying 1/z is not affine. Four-column
                               chords can miss by almost a whole texture period
                               at grazing angles; use exact perspective here. */
                            texx=portal_divu(uz<0?0:(u32)uz,inv)&63;
                        } else {
                            /* Constant depth only: u is affine, so rounded Q8
                               anchors differ from exact sampling by <1 texel
                               away from the zero clamp. Shared endpoints save
                               divisions without bending a perspective curve.
                               Occluded columns still advance tex_u; if they
                               skip an anchor, restart at the next visible one.
                               Tail blocks use powers of two, never a division
                               for the interpolation step or an off-wall sample. */
                            if(c>=tex_end) {
                                u16 start=c==tex_end?tex_endpoint:
                                    portal_divu(uz<0?0:(u32)uz,inv);
                                int shift=c+4<right?2:c+2<right?1:0;
                                int distance=c+1<right?1<<shift:0;
                                tex_u=(s32)start<<8;
                                tex_step=0;
                                tex_end=c+distance;
                                if(distance) {
                                    s32 end_iz=iz+(s32)((u32)izstep<<shift);
                                    s32 end_uz=uz+(s32)((u32)uzstep<<shift);
                                    u16 end_inv=(end_iz+128)>>8;
                                    if(!end_inv) end_inv=1;
                                    tex_endpoint=portal_divu(end_uz<0?0:(u32)end_uz,end_inv);
                                    tex_step=(s32)((u32)((s32)tex_endpoint-start)<<(8-shift));
                                }
                            }
                            texx=(tex_u>>8)&63;
                        }
                        tex=(inv<1365?packed_texture_1:packed_texture_0)+(texx<<8);
                    }
                    if(w->next<0 || opening_ceiling*16<=opening_floor) {
                        PORTAL_WALL_HIT(c,w);
                        portal_draw_wall(out,tex,ceiling_y,floor_y-1,top,bottom);
                        portal_bottom[c]=-1;
                    } else {
                        if(nc<sector->ceiling) {
                            int end=portal_height_y(h,player_z,nc);
                            portal_draw_wall(out,tex,ceiling_y,end-1,top,bottom);
                            if(end>top) top=end;
                        }
                        if(nf>sector_floor) {
                            int start=portal_floor_y(h,player_z,nf);
                            portal_draw_wall(out,tex,start,floor_y-1,top,bottom);
                            if(start<=bottom) bottom=start-1;
                        }
                        portal_top[c]=top>HALF_H?HALF_H:top;
                        portal_bottom[c]=bottom<top?-1:bottom;
                        open=bottom>=top;
                    }
                }
next_column:
                if(open && run<0) run=c;
                if(run>=0 && (!open || c==right-1)) {
                    int end=open?c+1:c;
                    if(count<PORTAL_STACK_SIZE)
                        portal_stack[count++]=(PortalWindow){w->next,run,end};
                    else portal_overflows++;
                    run=-1;
                }
            }
        }
    }
}

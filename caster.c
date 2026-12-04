/* 68000 fixed-point DDA raycaster. The bitmap is stored in VDP tile order. */
#include "assets.h"
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;
typedef long s32;
#define CTRL (*(volatile u16 *)0xc00004)
#define DATA (*(volatile u16 *)0xc00000)
#define DATA8 (*(volatile u8 *)0xa10003)
#define PADCTRL (*(volatile u8 *)0xa10009)
#define COLS 40
#define ROWS 18
#define RAYS 80
#define HALF_H 36
static u16 bitmap[COLS*ROWS*16];
volatile u16 vblank_ticks;
static u16 shown_fps;
#include "strips_generated.h"
/* DIVU.W is much faster than a general 32-bit software division here. */
static u16 div16(u16 n, u16 d) {
    u32 q=n;
    __asm__ volatile ("divu.w %1,%0" : "+d" (q) : "d" (d) : "cc");
    return (u16)q;
}
/* The Python program indexes world_map[x][y], not world_map[y][x]. */
static const char map[16][17] = {
"1111111111111111","1010000000000001","1010000011111101","1010000000000001",
"1010000000010001","1010100010010001","1010111010010001","1010100010010001",
"1010101110010111","1010100010010001","1010100010010001","1010100000000001",
"1000000000000001","1010111111111111","1010000000000001","1111111111111111"};
static void reg(u16 n,u16 v) { CTRL=0x8000 | (n<<8) | v; }
static void vram(u16 a) { CTRL=0x4000 | (a & 0x3fff); CTRL=(a>>14)&3; }
static void cram(void) { CTRL=0xc000; CTRL=0; }
static int wall(int x,int y) { return x<0 || x>=16 || y<0 || y>=16 || map[x][y]=='1'; }
static u16 pad(void) {
    u16 p;
    DATA8=0x40; __asm__ volatile ("nop\n\tnop\n\tnop");
    p=(u8)~DATA8 & 0x3f;
    return p;
}
static void init(void) {
    static const u8 regs[24]={4,0x14,0x30,0,7,0x78,0,0,0,0,0,0,0x81,0x37,0,2,1,0,0,0,0,0,0,0};
    int i,x,y;
    for(i=0;i<24;i++) reg(i,regs[i]);
    vram(0); for(i=0;i<32768;i++) DATA=0;
    cram(); DATA=0; DATA=0x0644; DATA=0x0246;
    for(i=0;i<13;i++) { int v=(i*7)/12; DATA=(v<<9)|(v<<5)|(v<<1); }
    /* Digits and FPS label use tiles following the framebuffer tiles. */
    {
        static const u8 glyphs[13][7]={
          {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},
          {14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
          {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
          {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
          {14,17,17,14,17,17,14},{14,17,17,15,1,1,14},
          {31,16,16,30,16,16,16},{30,17,17,30,16,16,16},
          {15,16,16,14,1,1,30}};
        vram((1+COLS*ROWS)*32);
        for(i=0;i<13;i++) for(y=0;y<8;y++) {
            u16 a=0,b=0; u8 bits=y<7?glyphs[i][y]:0;
            for(x=0;x<4;x++) a=(a<<4)|((bits&(16>>x))?15:0);
            for(x=4;x<8;x++) b=(b<<4)|((x==4 && (bits&1))?15:0);
            DATA=a; DATA=b;
        }
    }
    vram(0xc000);
    for(y=0;y<32;y++) for(x=0;x<64;x++) {
        u16 tile=0;
        if(y>=5 && y<23 && x<COLS) tile=1+(y-5)*COLS+x;
        if(y==0 && x<3) tile=1+COLS*ROWS+10+x;
        if(y==0 && (x==4 || x==5)) tile=1+COLS*ROWS;
        DATA=tile;
    }
    PADCTRL=0x40; DATA8=0x40;
    reg(1,0x74); /* Display and vertical interrupt enabled. */
    __asm__ volatile ("move.w #0x2000,%%sr" ::: "cc", "memory");
}
static void render(int px,int py,int angle) {
    int c,i;
    int dx=sintab[(angle+64)&255],dy=sintab[angle&255];
    /* The horizon falls on a tile boundary: fill sky and floor as words. */
    for(i=0;i<COLS*ROWS*8;i++) bitmap[i]=0x1111;
    for(;i<COLS*ROWS*16;i++) bitmap[i]=0x2222;
    for(c=0;c<RAYS;c++) {
        /* 80 rays over a 90-degree camera plane; each covers 4x4 pixels. */
        int plane=ray_plane[c];
        int rx=dx-((s32)(short)dy*(short)plane)/64;
        int ry=dy+((s32)(short)dx*(short)plane)/64;
        int mx=px>>8,my=py>>8, sx=rx<0?-1:1, sy=ry<0?-1:1;
        unsigned ax=rx<0?-rx:rx, ay=ry<0?-ry:ry;
        s32 ddx=ax ? reciprocal[ax] : 0x7fffff;
        s32 ddy=ay ? reciprocal[ay] : 0x7fffff;
        s32 tx=ax ? ((u32)(u16)ddx*(u16)(sx<0?(px&255):256-(px&255)))>>8 : 0x7fffff;
        s32 ty=ay ? ((u32)(u16)ddy*(u16)(sy<0?(py&255):256-(py&255)))>>8 : 0x7fffff;
        s32 dist; int side, texx, height, top, visible;
        u16 step, texpos;
        u16 *out=bitmap+((unsigned)c>>1)*16+(c&1);
        do {
            if(tx<ty) { dist=tx; tx+=ddx; mx+=sx; side=0; }
            else { dist=ty; ty+=ddy; my+=sy; side=1; }
        } while(!wall(mx,my));
        if(dist<16) dist=16;
        texx=((side ? px+((s32)(short)dist*(short)rx)/256 : py+((s32)(short)dist*(short)ry)/256)&255)>>2;
        height=dist>9000 ? 1 : wall_height[dist];
        top=(HALF_H-height)/2;
        step=texture_step[height];
        texpos=top<0 ? (u16)(-top*step) : 0;
        visible=height>HALF_H ? HALF_H : height;
        /* The generated strip mirrors samples across its vertical midpoint. */
        strips[visible-1](out,
            (dist>768 ? packed_texture_1 : packed_texture_0)+texx,
            texpos,step);
    }
}
static void present(void) {
    u32 source=(u32)bitmap >> 1;
    /* Transfer the tile bitmap from work RAM using the VDP's 68k DMA mode. */
    while(CTRL&8) {} while(!(CTRL&8)) {}
    reg(19,(COLS*ROWS*16)&255); reg(20,(COLS*ROWS*16)>>8);
    reg(21,source&255); reg(22,(source>>8)&255); reg(23,(source>>16)&127);
    CTRL=0x4020; CTRL=0x0080;
    vram(0xc000+8);
    DATA=1+COLS*ROWS+div16(shown_fps,10);
    DATA=1+COLS*ROWS+(shown_fps%10);
}
void game_main(void) {
    int px=800,py=800,angle=64;
    u16 start, frames=0;
    u16 hz=(*(volatile u8 *)0xa10001 & 0x40) ? 50 : 60;
    init();
    start=vblank_ticks;
    for(;;) {
        u16 p=pad(); int dx=0,dy=0;
        if(p&4) angle=(angle-2)&255;
        if(p&8) angle=(angle+2)&255;
        if(p&1) { dx=sintab[(angle+64)&255]/16; dy=sintab[angle]/16; }
        if(p&2) { dx=-sintab[(angle+64)&255]/16; dy=-sintab[angle]/16; }
        if(dx && !wall((px+dx+(dx>0?96:-96))>>8,py>>8)) px+=dx;
        if(dy && !wall(px>>8,(py+dy+(dy>0?96:-96))>>8)) py+=dy;
        render(px,py,angle); present();
        frames++;
        {
            u16 now=vblank_ticks, elapsed=now-start;
            if(elapsed>=hz) {
                u32 value=((u32)frames*hz+elapsed/2)/elapsed;
                shown_fps=value>99?99:(u16)value;
                frames=0; start=now;
            }
        }
    }
}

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

/* Аппаратное 16x16->32 знаковое умножение вместо медленного __mulsi3 */
static inline s32 muls16(short a, short b) {
    s32 res = a;
    __asm__ volatile ("muls.w %1, %0" : "+d" (res) : "d" (b) : "cc");
    return res;
}

/* Быстрая заливка неба (0x1111) и пола (0x2222) через MOVEM.L */
static void clear_sky_floor(void) {
    __asm__ volatile (
        "movem.l %%d0-%%d7/%%a0-%%a1, -(%%sp)\n\t"
        "lea     bitmap, %%a0\n\t"
        "move.l  #0x11111111, %%d0\n\t"
        "move.l  %%d0, %%d1\n\t"
        "move.l  %%d0, %%d2\n\t"
        "move.l  %%d0, %%d3\n\t"
        "move.l  %%d0, %%d4\n\t"
        "move.l  %%d0, %%d5\n\t"
        "move.l  %%d0, %%d6\n\t"
        "movea.l %%d0, %%a1\n\t"
        "move.w  #359, %%d7\n\t"      /* 360 * 32 байта = 11520 байт (верхняя половина) */
        "1:\n\t"
        "movem.l %%d0-%%d6/%%a1, (%%a0)\n\t"
        "lea     32(%%a0), %%a0\n\t"
        "dbra    %%d7, 1b\n\t"
        "move.l  #0x22222222, %%d0\n\t"
        "move.l  %%d0, %%d1\n\t"
        "move.l  %%d0, %%d2\n\t"
        "move.l  %%d0, %%d3\n\t"
        "move.l  %%d0, %%d4\n\t"
        "move.l  %%d0, %%d5\n\t"
        "move.l  %%d0, %%d6\n\t"
        "movea.l %%d0, %%a1\n\t"
        "move.w  #359, %%d7\n\t"      /* 360 * 32 байта = 11520 байт (нижняя половина) */
        "2:\n\t"
        "movem.l %%d0-%%d6/%%a1, (%%a0)\n\t"
        "lea     32(%%a0), %%a0\n\t"
        "dbra    %%d7, 2b\n\t"
        "movem.l (%%sp)+, %%d0-%%d7/%%a0-%%a1\n\t"
        ::: "cc", "memory"
    );
}

static u16 div16(u16 n, u16 d) {
    u32 q=n;
    __asm__ volatile ("divu.w %1,%0" : "+d" (q) : "d" (d) : "cc");
    return (u16)q;
}

static const char map[16][17] = {
"1111111111111111","1010000000000001","1010000011111101","1010000000000001",
"1010000000010001","1010100010010001","1010111010010001","1010100010010001",
"1010101110010111","1010100010010001","1010100010010001","1010100000000001",
"1000000000000001","1010111111111111","1010000000000001","1111111111111111"};

static u8 flat_map[256];

static void reg(u16 n,u16 v) { CTRL=0x8000 | (n<<8) | v; }
static void vram(u16 a) { CTRL=0x4000 | (a & 0x3fff); CTRL=(a>>14)&3; }
static void cram(void) { CTRL=0xc000; CTRL=0; }
static int wall(int x,int y) { return x<0 || x>=16 || y<0 || y>=16 || flat_map[(x<<4)|y]; }

static u16 pad(void) {
    u16 p;
    DATA8=0x40; __asm__ volatile ("nop\n\tnop\n\tnop");
    p=(u8)~DATA8 & 0x3f;
    return p;
}

static void init(void) {
    static const u8 regs[24]={4,0x14,0x30,0,7,0x78,0,0,0,0,0,0,0x81,0x37,0,2,1,0,0,0,0,0,0,0};
    int i,x,y;
    for(x=0;x<16;x++)
        for(y=0;y<16;y++)
            flat_map[(x<<4)|y] = (map[x][y] == '1') ? 1 : 0;

    for(i=0;i<24;i++) reg(i,regs[i]);
    vram(0); for(i=0;i<32768;i++) DATA=0;
    cram(); DATA=0; DATA=0x0644; DATA=0x0246;
    for(i=0;i<13;i++) { int v=(i*7)/12; DATA=(v<<9)|(v<<5)|(v<<1); }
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
    reg(1,0x74);
    __asm__ volatile ("move.w #0x2000,%%sr" ::: "cc", "memory");
}

static void render(int px,int py,int angle) {
    int c;
    short dx=sintab[(angle+64)&255], dy=sintab[angle&255];
    u8 p_frac_x = px & 255;
    u8 p_frac_y = py & 255;
    int start_mx = px >> 8;
    int start_my = py >> 8;

    clear_sky_floor();

    for(c=0;c<RAYS;c++) {
        short plane=ray_plane[c];
        short rx=dx - (muls16(dy, plane) >> 6);
        short ry=dy + (muls16(dx, plane) >> 6);
        int mx=start_mx, my=start_my;
        int sx, sy, step_idx_x, step_idx_y;
        unsigned ax, ay;
        s32 ddx, ddy, tx, ty;
        s32 dist;
        int side, texx, height, top, visible;
        u16 step, texpos;
        u16 *out=bitmap+((unsigned)c>>1)*16+(c&1);

        if(rx < 0) { sx = -1; step_idx_x = -16; ax = -rx; }
        else       { sx =  1; step_idx_x =  16; ax =  rx; }

        if(ry < 0) { sy = -1; step_idx_y = -1;  ay = -ry; }
        else       { sy =  1; step_idx_y =  1;  ay =  ry; }

        ddx = ax ? reciprocal[ax] : 0x7fffff;
        ddy = ay ? reciprocal[ay] : 0x7fffff;

        tx = ax ? ((u32)(u16)ddx * (u16)(sx < 0 ? p_frac_x : 256 - p_frac_x)) >> 8 : 0x7fffff;
        ty = ay ? ((u32)(u16)ddy * (u16)(sy < 0 ? p_frac_y : 256 - p_frac_y)) >> 8 : 0x7fffff;

        /* Линейный индекс по карте без вызова wall() и проверок границ */
        int map_idx = (mx << 4) | my;
        do {
            if(tx < ty) { dist = tx; tx += ddx; map_idx += step_idx_x; side = 0; }
            else        { dist = ty; ty += ddy; map_idx += step_idx_y; side = 1; }
        } while(!flat_map[map_idx]);

        if(dist < 16) dist = 16;
        texx = ((side ? px + (muls16((short)dist, rx) >> 8)
                      : py + (muls16((short)dist, ry) >> 8)) & 255) >> 2;

        height = dist > 9000 ? 1 : wall_height[dist];
        top = (HALF_H - height) >> 1;
        step = texture_step[height];
        texpos = top < 0 ? (u16)(-top * step) : 0;
        visible = height > HALF_H ? HALF_H : height;

        /* texx << 5 потому что каждый столбец в packed_texture занимает 32 слова */
        draw_strip_asm(out,
            (dist > 768 ? packed_texture_1 : packed_texture_0) + (texx << 5),
            texpos, step, visible);
    }
}

static void present(void) {
    u32 source=(u32)bitmap >> 1;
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


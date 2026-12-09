/* 68000 fixed-point DDA raycaster: 112 rays (224x144), 64x40 map, 45-deg walls, solid steps, status bar. */
#include "assets.h"
#include "doom_map.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;
typedef long s32;

#define CTRL (*(volatile u16 *)0xc00004)
#define DATA (*(volatile u16 *)0xc00000)
#define DATA8 (*(volatile u8 *)0xa10003)
#define PADCTRL (*(volatile u8 *)0xa10009)

#define COLS 28
#define ROWS 18
#define RAYS 112
#define HALF_H 36
#define VIEW_X 6

#define MAP_W 64
#define MAP_H 40
#define MAP_SIZE (MAP_W * MAP_H)

/* VRAM tile layout:
   0          = empty background
   1 .. 504   = 3D viewport (COLS * ROWS = 504 tiles)
   505 .. 517 = digits and FPS label font (13 tiles)
   518 .. 557 = 1x1 minimap (8x5 tiles = 64x40 pixels)
   558 .. 669 = Doom status bar (28x4 tiles = 224x32 pixels)
*/
#define FONT_TILE_BASE (1 + COLS * ROWS)
#define MAP_TILE_BASE  (FONT_TILE_BASE + 13)
#define MAP_TILES_X    (MAP_W / 8) /* 8 tiles */
#define MAP_TILES_Y    (MAP_H / 8) /* 5 tiles */
#define MAP_TILES_CNT  (MAP_TILES_X * MAP_TILES_Y) /* 40 tiles */

#define SBAR_W         224
#define SBAR_H         32
#define SBAR_TILES_X   28
#define SBAR_TILES_Y   4
#define SBAR_TILES_CNT (SBAR_TILES_X * SBAR_TILES_Y) /* 112 tiles */
#define SBAR_TILE_BASE (MAP_TILE_BASE + MAP_TILES_CNT)

static u16 bitmap[COLS * ROWS * 16];
static u16 minimap_buf[MAP_TILES_CNT * 16];
static u16 sbar_buf[SBAR_TILES_CNT * 16];
volatile u16 vblank_ticks;
static u16 shown_fps;

static u16 row_byte_offset[HALF_H];

#include "strips_generated.h"

static inline s32 muls16(short a, short b) {
    s32 res = a;
    __asm__ volatile ("muls.w %1, %0" : "+d" (res) : "d" (b) : "cc");
    return res;
}

/* Fast hardware 32-bit by 16-bit signed division instead of slow software __divsi3 */
static inline short divs32_16(s32 num, short den) {
    __asm__ volatile ("divs.w %1, %0" : "+d" (num) : "d" (den) : "cc");
    return (short)num;
}

static u16 div16(u16 n, u16 d) {
    u32 q = n;
    __asm__ volatile ("divu.w %1,%0" : "+d" (q) : "d" (d) : "cc");
    return (u16)q;
}

static u16 mod16(u16 n, u16 d) {
    u32 q = n;
    __asm__ volatile ("divu.w %1,%0" : "+d" (q) : "d" (d) : "cc");
    return (u16)(q >> 16);
}

/* Fast sky (0x1111) and floor (0x2222) fill for 28x18 tiles (8064 bytes per half) */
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
        "move.w  #251, %%d7\n\t"      /* 252 * 32 = 8064 bytes (top half) */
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
        "move.w  #251, %%d7\n\t"      /* 252 * 32 = 8064 bytes (bottom half) */
        "2:\n\t"
        "movem.l %%d0-%%d6/%%a1, (%%a0)\n\t"
        "lea     32(%%a0), %%a0\n\t"
        "dbra    %%d7, 2b\n\t"
        "movem.l (%%sp)+, %%d0-%%d7/%%a0-%%a1\n\t"
        ::: "cc", "memory"
    );
}

static void draw_span(u8 *out, const u8 *tex, int y0, int y1, u16 pos, u16 step) {
    int y;
    if (y0 < 0) {
        pos += (u16)(-y0) * step;
        y0 = 0;
    }
    if (y1 >= HALF_H) y1 = HALF_H - 1;
    for (y = y0; y <= y1; y++) {
        u8 p = tex[(pos >> 8) & 31];
        u8 *dst = out + row_byte_offset[y];
        pos += step;
        dst[0] = p;
        dst[4] = p;
        dst[8] = p;
        dst[12] = p;
    }
}

/* Fill vertical column span with a solid color (used for step risers and step floors) */
static void fill_solid_span(u8 *out, u8 col_byte, int y0, int y1) {
    int y;
    if (y0 < 0) y0 = 0;
    if (y1 >= HALF_H) y1 = HALF_H - 1;
    for (y = y0; y <= y1; y++) {
        u8 *dst = out + row_byte_offset[y];
        dst[0] = col_byte;
        dst[4] = col_byte;
        dst[8] = col_byte;
        dst[12] = col_byte;
    }
}

static u8 flat_map[MAP_SIZE];

static inline int cell_floor_z(u8 tile) {
    switch (tile) {
        case TILE_EMPTY:  return 0;
        case TILE_STEP_1: return 1;
        case TILE_STEP_2: return 2;
        case TILE_PODIUM: return 3;
        default:          return -1;
    }
}

/* Dark grey shade for horizontal step floor surfaces */
static inline u8 step_floor_shade(int z) {
    if (z == 1) return 0x55;
    if (z == 2) return 0x44;
    if (z >= 3) return 0x33;
    return 0x22;
}

/* Lighter grey shade for untextured vertical step risers */
static inline u8 step_riser_shade(int z, int side) {
    u8 base = 8;
    if (z == 2) base = 9;
    else if (z >= 3) base = 10;
    if (side) base--;
    return (u8)((base << 4) | base);
}

static void reg(u16 n, u16 v) { CTRL = 0x8000 | (n << 8) | v; }
static void vram(u16 a) { CTRL = 0x4000 | (a & 0x3fff); CTRL = (a >> 14) & 3; }
static void cram(void) { CTRL = 0xc000; CTRL = 0; }

/* ---------------- Doom Status Bar (224x32 pixels = 28x4 tiles) ----------------
   Центральный блок лица (24x29) размещён в масштабе 1:1 пикселю на тайлах tx=12..15 (x=96..127).
   Остальные панели пропорционально сдвинуты вправо на +4 пикселя. */

static inline void sbar_pset(int x, int y, u8 col) {
    u8 *tile_ptr;
    u8 b;
    if ((unsigned)x >= SBAR_W || (unsigned)y >= SBAR_H) return;
    tile_ptr = (u8 *)&sbar_buf[((y >> 3) * SBAR_TILES_X + (x >> 3)) * 16];
    b = tile_ptr[((y & 7) << 2) + ((x & 7) >> 1)];
    if (x & 1) b = (b & 0xf0) | (col & 0x0f);
    else       b = (b & 0x0f) | ((col & 0x0f) << 4);
    tile_ptr[((y & 7) << 2) + ((x & 7) >> 1)] = b;
}

static void sbar_fill_rect(int x0, int y0, int w, int h, u8 col) {
    int x, y;
    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++)
            sbar_pset(x, y, col);
}

/* Beveled stone panel with 45-degree corner miters */
static void sbar_panel(int x0, int y0, int w, int h) {
    int x, y;
    int x1 = x0 + w - 1;
    int y1 = y0 + h - 1;
    for (y = y0; y <= y1; y++) {
        for (x = x0; x <= x1; x++) {
            u8 c = 6;
            u32 hval = (u32)(x * 37 + y * 17) ^ (u32)(x * 13);
            if ((hval & 7) == 0) c = 5;
            else if ((hval & 7) == 1) c = 7;

            if (y == y0 && x < x1) c = 10;
            else if (x == x0 && y < y1) c = 9;
            else if (y == y1 && x > x0) c = 3;
            else if (x == x1 && y > y0) c = 4;
            else if (y == y0 + 1 && x > x0 && x < x1 - 1) c = 8;
            else if (x == x0 + 1 && y > y0 && y < y1 - 1) c = 8;
            else if (y == y1 - 1 && x > x0 + 1 && x < x1) c = 5;
            else if (x == x1 - 1 && y > y0 + 1 && y < y1) c = 5;

            sbar_pset(x, y, c);
        }
    }
}

/* Recessed well for weapon slots, mugshot, and keycards */
static void sbar_recess(int x0, int y0, int w, int h, u8 fill_col) {
    int x, y;
    int x1 = x0 + w - 1;
    int y1 = y0 + h - 1;
    for (y = y0; y <= y1; y++) {
        for (x = x0; x <= x1; x++) {
            u8 c = fill_col;
            if (y == y0 && x < x1) c = 3;
            else if (x == x0 && y < y1) c = 3;
            else if (y == y1 && x > x0) c = 9;
            else if (x == x1 && y > y0) c = 8;
            sbar_pset(x, y, c);
        }
    }
}

/* Beveled panel & recess using Palette 1 stone indices (12..15) for mugshot tiles tx=12..15 */
static void sbar_mugshot_frame(void) {
    int x, y;
    /* Outer stone frame x=96..127, y=0..31 (aligned strictly to tile columns 12..15) */
    for (y = 0; y < 32; y++) {
        for (x = 96; x < 128; x++) {
            u8 c = 13;
            if (y == 0 && x < 127) c = 15;
            else if (x == 96 && y < 31) c = 15;
            else if (y == 31 && x > 96) c = 12;
            else if (x == 127 && y > 0) c = 12;
            else if (y == 1 && x > 96 && x < 126) c = 14;
            else if (x == 97 && y > 0 && y < 30) c = 14;
            sbar_pset(x, y, c);
        }
    }
    /* Recessed black well x=98..125, y=1..30 (28x30 inner area around 24x29 face) */
    for (y = 1; y <= 30; y++) {
        for (x = 98; x <= 125; x++) {
            u8 c = 1; /* Black background in Palette 1 */
            if (y == 1 && x < 125) c = 12;
            else if (x == 98 && y < 30) c = 12;
            else if (y == 30 && x > 98) c = 15;
            else if (x == 125 && y > 1) c = 14;
            sbar_pset(x, y, c);
        }
    }
}

/* Tiny 3x5 uppercase font for status bar labels */
static const u8 tiny_glyphs[20][5] = {
    {2,5,7,5,5}, /* 0: A */
    {6,5,6,5,6}, /* 1: B */
    {3,4,4,4,3}, /* 2: C */
    {7,4,6,4,7}, /* 3: E */
    {5,5,7,5,5}, /* 4: H */
    {7,2,2,2,7}, /* 5: I */
    {5,6,4,6,5}, /* 6: K */
    {4,4,4,4,7}, /* 7: L */
    {5,7,7,5,5}, /* 8: M */
    {2,5,5,5,2}, /* 9: O */
    {6,5,6,4,4}, /* 10: P */
    {6,5,6,5,5}, /* 11: R */
    {3,4,2,1,6}, /* 12: S */
    {7,2,2,2,2}, /* 13: T */
    {5,5,5,5,7}, /* 14: U */
    {5,1,2,4,5}, /* 15: % */
    {1,1,2,4,4}, /* 16: / */
    {2,6,2,2,7}, /* 17: 1 */
    {6,1,2,4,7}, /* 18: 2 */
    {6,1,2,1,6}  /* 19: 3 */
};

static void sbar_draw_tiny_glyph(int x0, int y0, int idx, u8 col) {
    int r, c;
    for (r = 0; r < 5; r++) {
        u8 row = tiny_glyphs[idx][r];
        for (c = 0; c < 3; c++) {
            if (row & (4 >> c)) sbar_pset(x0 + c, y0 + r, col);
        }
    }
}

static void sbar_draw_word(int x0, int y0, const u8 *seq, int len, u8 col) {
    int i;
    for (i = 0; i < len; i++)
        sbar_draw_tiny_glyph(x0 + i * 4, y0, seq[i], col);
}

/* 3x5 digits for ammo / arms / max counters */
static const u8 small_digits[10][5] = {
    {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,3,1,7}, {5,5,7,1,1},
    {7,4,7,1,7}, {7,4,7,5,7}, {7,1,2,2,2}, {7,5,7,5,7}, {7,5,7,1,7}
};

static void sbar_draw_small_num(int x_right, int y0, int val, int digits, u8 col) {
    int i;
    for (i = 0; i < digits; i++) {
        int d = mod16((u16)val, 10);
        int r, c;
        int x0 = x_right - (i + 1) * 4 + 1;
        val = div16((u16)val, 10);
        for (r = 0; r < 5; r++) {
            u8 row = small_digits[d][r];
            for (c = 0; c < 3; c++) {
                if (row & (4 >> c)) sbar_pset(x0 + c, y0 + r, col);
            }
        }
        if (val == 0) break;
    }
}

/* Bold 8x14 big Doom-style digits for AMMO, HEALTH, ARMOR */
static const u8 big_digits[10][14] = {
    {0x3c,0x7e,0xe7,0xc3,0xc3,0xc3,0xc3,0xc3,0xc3,0xc3,0xc3,0xe7,0x7e,0x3c}, /* 0 */
    {0x18,0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7e,0x7e}, /* 1 */
    {0x3c,0x7e,0xe7,0xc3,0x03,0x06,0x0c,0x18,0x30,0x60,0xc0,0xc3,0xff,0xff}, /* 2 */
    {0x3c,0x7e,0xe7,0xc3,0x03,0x1e,0x1e,0x03,0x03,0x03,0xc3,0xe7,0x7e,0x3c}, /* 3 */
    {0x06,0x0e,0x1e,0x36,0x66,0xc6,0xc6,0xff,0xff,0x06,0x06,0x06,0x0f,0x0f}, /* 4 */
    {0xff,0xff,0xc0,0xc0,0xfc,0xfe,0x07,0x03,0x03,0x03,0xc3,0xe7,0x7e,0x3c}, /* 5 */
    {0x3c,0x7e,0xe7,0xc0,0xc0,0xfc,0xfe,0xe7,0xc3,0xc3,0xc3,0xe7,0x7e,0x3c}, /* 6 */
    {0xff,0xff,0xc3,0x03,0x06,0x0c,0x18,0x18,0x30,0x30,0x30,0x30,0x30,0x30}, /* 7 */
    {0x3c,0x7e,0xe7,0xc3,0xc3,0x7e,0x7e,0xc3,0xc3,0xc3,0xc3,0xe7,0x7e,0x3c}, /* 8 */
    {0x3c,0x7e,0xe7,0xc3,0xc3,0xc3,0x7f,0x3f,0x03,0x03,0xc3,0xe7,0x7e,0x3c}  /* 9 */
};

static void sbar_draw_big_digit(int x0, int y0, int d) {
    int r, c;
    for (r = 0; r < 14; r++) {
        u8 bits = big_digits[d][r];
        u8 col = (r < 3) ? 15 : ((r > 10) ? 11 : 14);
        for (c = 0; c < 8; c++) {
            if (bits & (0x80 >> c)) {
                sbar_pset(x0 + c, y0 + r, col);
                if (c + 1 < 8 && !(bits & (0x40 >> c)))
                    sbar_pset(x0 + c + 1, y0 + r, 3);
            }
        }
    }
}

static void sbar_draw_big_percent(int x0, int y0) {
    static const u8 pct[14] = {
        0x62,0xf6,0xfc,0x6c,0x18,0x18,0x30,0x30,0x60,0x66,0xcf,0x8f,0x06,0x00
    };
    int r, c;
    for (r = 0; r < 14; r++) {
        u8 bits = pct[r];
        u8 col = (r < 3) ? 15 : ((r > 10) ? 11 : 14);
        for (c = 0; c < 8; c++) {
            if (bits & (0x80 >> c)) sbar_pset(x0 + c, y0 + r, col);
        }
    }
}

static void sbar_draw_big_num(int x_right, int y0, int val, int show_pct) {
    int x = x_right;
    if (show_pct) {
        x -= 8;
        sbar_draw_big_percent(x, y0);
    }
    do {
        int d = mod16((u16)val, 10);
        val = div16((u16)val, 10);
        x -= 9;
        sbar_draw_big_digit(x, y0, d);
    } while (val > 0);
}

/* Doomguy 1:1 pixel-art mugshot (24x29) centered at x=100..123, y=2..30 inside tiles tx=12..15 */
static void sbar_draw_mugshot(int look_dir) {
    static const u8 face_rows[29][24] = {
        { 0, 0, 0, 0, 0, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 3, 3, 3, 3, 0, 0, 0, 0, 0},
        { 0, 0, 0, 2, 3, 3, 4, 5, 7, 7, 8, 8, 8, 7, 7, 7, 4, 3, 3, 3, 2, 0, 0, 0},
        { 0, 0, 2, 3, 4, 5, 7, 7, 8, 8, 7, 7, 5, 5, 5, 5, 5, 4, 4, 3, 3, 2, 0, 0},
        { 0, 0, 2, 4, 4, 4, 5, 7, 7, 4, 7, 5, 7, 4, 4, 4, 4, 3, 3, 2, 2, 2, 0, 0},
        { 0, 2, 3, 3, 4, 3, 5, 5, 5, 5, 5, 5, 3, 5, 3, 3, 3, 3, 2, 2, 2, 2, 2, 0},
        { 0, 2, 3, 3, 3, 3, 5, 3, 5, 3, 3, 5, 4, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 0},
        { 0, 2, 3, 3, 4, 4, 3, 4, 3, 4, 4, 4, 3, 5, 5, 4, 4, 4, 3, 3, 3, 3, 2, 0},
        { 0, 2, 3, 3, 4, 5, 4, 3, 7, 3, 4, 5, 7, 7, 5, 7, 5, 5, 5, 3, 3, 3, 2, 0},
        { 0, 2, 3, 3, 5, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 5, 3, 3, 2, 0},
        { 0, 2, 3, 4, 5, 8, 8, 8, 7, 7, 7, 7, 7, 7, 7, 7, 8, 8, 8, 5, 3, 3, 2, 0},
        { 0, 2, 3, 4, 5, 8,10, 8, 8, 7, 7, 5, 5, 7, 7, 8,10,10, 8, 5, 4, 3, 2, 0},
        { 0, 2, 3, 4, 7,10,10,10,10, 8, 8, 8, 8, 8,10,10, 7, 3, 1, 2, 4, 3, 2, 0},
        { 7, 4, 3, 4, 2, 3, 3, 7, 8,10, 7,10,10, 7,10, 5, 1, 3, 4, 4, 4, 3, 3, 7},
        { 7, 3, 3, 7, 4, 3, 2, 2, 2, 1, 3, 7, 7, 3, 1, 1, 1, 3, 3, 7, 5, 3, 3, 7},
        { 5, 3, 3, 7, 4, 9, 9, 6, 1, 1, 3, 3, 3, 3, 1, 6, 9, 6, 1, 4, 7, 3, 3, 5},
        { 4, 3, 4, 7, 5, 7,10, 7, 3, 3, 5, 8, 8, 5, 3, 3, 7,10, 7, 5, 7, 4, 3, 3},
        { 4, 3, 4, 8, 8, 7, 7, 5, 7, 8, 7,10,10, 7, 8, 7, 5, 7, 7, 8, 8, 4, 3, 4},
        { 5, 3, 5, 8, 8,10, 8, 8, 8,10, 8,10,10, 8,10,10, 8, 8,10, 8, 8, 5, 3, 5},
        { 0, 3, 4, 7, 7, 7, 8,10,10, 8, 8,10,11, 8, 8,10,10, 8, 7, 7, 7, 4, 3, 0},
        { 0, 3, 4, 5, 7, 8,10,11, 8, 7, 7, 7, 7, 5, 7, 8,11,10, 7, 7, 5, 4, 3, 0},
        { 0, 0, 4, 7, 5, 8,10,10, 7, 3, 4, 4, 4, 4, 3, 7,10,10, 8, 7, 7, 4, 0, 0},
        { 0, 0, 3, 8, 5,10,10, 7, 8, 8, 7, 7, 7, 7, 8, 8, 7,10,10, 5, 8, 3, 0, 0},
        { 0, 0, 3, 7, 7, 8,10, 8, 8,10,10, 8, 8,10,10, 8, 8,10, 8, 7, 7, 3, 0, 0},
        { 0, 0, 0, 4, 7, 8, 8, 5, 4, 4, 5, 5, 4, 5, 5, 4, 5, 8, 8, 7, 4, 0, 0, 0},
        { 0, 0, 0, 3, 5, 7, 8, 8, 8, 8,10,10,10, 8, 8, 8, 8, 8, 7, 5, 3, 0, 0, 0},
        { 0, 0, 0, 0, 3, 5, 8, 8, 8, 7, 5, 4, 4, 5, 7, 8, 8, 8, 5, 3, 0, 0, 0, 0},
        { 0, 0, 0, 0, 0, 3, 7, 8, 8, 8, 8, 8, 8, 7, 8, 8, 8, 7, 3, 0, 0, 0, 0, 0},
        { 0, 0, 0, 0, 0, 0, 3, 4, 7, 8,10,11,11, 8, 8, 7, 4, 3, 0, 0, 0, 0, 0, 0},
        { 0, 0, 0, 0, 0, 0, 0, 0, 3, 5, 7, 7, 7, 7, 5, 3, 0, 0, 0, 0, 0, 0, 0, 0}
    };
    int r, c;
    /* Clear inner well x=99..124, y=2..29 with black (index 1 in Palette 1) */
    sbar_fill_rect(99, 2, 26, 28, 1);

    for (r = 0; r < 29; r++) {
        for (c = 0; c < 24; c++) {
            u8 p = face_rows[r][c];
            if (p) sbar_pset(100 + c, 2 + r, p);
        }
    }

    /* Eye gaze direction (row 14 = y 16) */
    if (look_dir < 0) {
        /* Look left */
        sbar_pset(105, 16, 1); sbar_pset(106, 16, 9); sbar_pset(107, 16, 9);
        sbar_pset(115, 16, 1); sbar_pset(116, 16, 9); sbar_pset(117, 16, 6);
    } else if (look_dir > 0) {
        /* Look right */
        sbar_pset(105, 16, 9); sbar_pset(106, 16, 9); sbar_pset(107, 16, 1);
        sbar_pset(115, 16, 6); sbar_pset(116, 16, 9); sbar_pset(117, 16, 1);
    }
}

/* Upload the 16 center mugshot tiles (tx=12..15, ty=0..3) to VRAM */
static void upload_sbar_mugshot_tiles(void) {
    int ty, tx, i;
    for (ty = 0; ty < SBAR_TILES_Y; ty++) {
        vram((SBAR_TILE_BASE + ty * SBAR_TILES_X + 12) * 32);
        for (tx = 12; tx <= 15; tx++) {
            const u16 *src = &sbar_buf[(ty * SBAR_TILES_X + tx) * 16];
            for (i = 0; i < 16; i++) DATA = src[i];
        }
    }
}

/* Build full static status bar once at startup and upload all 112 tiles to VRAM */
static void init_status_bar(void) {
    static const u8 w_ammo[4]   = {0, 8, 8, 9};       /* AMMO */
    static const u8 w_health[6] = {4, 3, 0, 7, 13, 4}; /* HEALTH */
    static const u8 w_arms[4]   = {0, 11, 8, 12};     /* ARMS */
    static const u8 w_armor[5]  = {0, 11, 8, 9, 11};  /* ARMOR */
    static const u8 w_bull[4]   = {1, 14, 7, 7};      /* BULL */
    static const u8 w_shel[4]   = {12, 4, 3, 7};      /* SHEL */
    static const u8 w_rckt[4]   = {11, 2, 6, 13};     /* RCKT */
    static const u8 w_cell[4]   = {2, 3, 7, 7};       /* CELL */
    int i, row, col;

    for (i = 0; i < SBAR_TILES_CNT * 16; i++) sbar_buf[i] = 0;

    /* 7 stone panels scaled across 224x32 status bar to accommodate 32px mugshot block (x=96..127) */
    sbar_panel(0,   0, 33, 32); /* AMMO (x=0..32) */
    sbar_panel(33,  0, 41, 32); /* HEALTH (x=33..73) */
    sbar_panel(74,  0, 22, 32); /* ARMS (x=74..95) */
    sbar_mugshot_frame();       /* Mugshot frame (x=96..127, tiles tx=12..15, Palette 1) */
    sbar_panel(128, 0, 40, 32); /* ARMOR (x=128..167) */
    sbar_panel(168, 0, 9,  32); /* Keycards (x=168..176) */
    sbar_panel(177, 0, 47, 32); /* BULL / SHEL / RCKT / CELL (x=177..223) */

    /* Section labels */
    sbar_draw_word(9,   25, w_ammo,   4, 11);
    sbar_draw_word(42,  25, w_health, 6, 11);
    sbar_draw_word(77,  25, w_arms,   4, 11);
    sbar_draw_word(138, 25, w_armor,  5, 11);

    /* AMMO, HEALTH, ARMOR values */
    sbar_draw_big_num(30,  5, 50,  0);
    sbar_draw_big_num(72,  5, 100, 1);
    sbar_draw_big_num(166, 5, 0,   1);

    /* ARMS 2..7 weapon slots */
    for (row = 0; row < 2; row++) {
        for (col = 0; col < 3; col++) {
            int idx = row * 3 + col;
            int gx = 76 + col * 6;
            int gy = 3 + row * 9;
            sbar_recess(gx, gy, 6, 8, 4);
            sbar_draw_small_num(gx + 4, gy + 2, idx + 2, 1, idx == 0 ? 15 : 8);
        }
    }

    /* Center 1:1 mugshot */
    sbar_draw_mugshot(0);

    /* Keycard slots */
    sbar_recess(169, 2,  7, 8, 4);
    sbar_recess(169, 11, 7, 8, 4);
    sbar_recess(169, 20, 7, 8, 4);

    /* Right ammo table: BULL, SHEL, RCKT, CELL */
    sbar_draw_word(179, 3,  w_bull, 4, 10);
    sbar_draw_word(179, 10, w_shel, 4, 10);
    sbar_draw_word(179, 17, w_rckt, 4, 10);
    sbar_draw_word(179, 24, w_cell, 4, 10);

    sbar_draw_small_num(206, 3,  50,  3, 15);
    sbar_draw_small_num(206, 10, 0,   3, 15);
    sbar_draw_small_num(206, 17, 0,   3, 15);
    sbar_draw_small_num(206, 24, 0,   3, 15);

    sbar_draw_tiny_glyph(207, 3,  16, 10);
    sbar_draw_tiny_glyph(207, 10, 16, 10);
    sbar_draw_tiny_glyph(207, 17, 16, 10);
    sbar_draw_tiny_glyph(207, 24, 16, 10);

    sbar_draw_small_num(222, 3,  200, 3, 15);
    sbar_draw_small_num(222, 10, 50,  3, 15);
    sbar_draw_small_num(222, 17, 50,  3, 15);
    sbar_draw_small_num(222, 24, 300, 3, 15);

    vram(SBAR_TILE_BASE * 32);
    for (i = 0; i < SBAR_TILES_CNT * 16; i++) DATA = sbar_buf[i];
}

/* ---------------- Minimap (64x40 pixels = 8x5 tiles) ---------------- */

static void update_minimap(int px, int py) {
    int mx, my, i;
    int pmx = px >> 8;
    int pmy = py >> 8;
    u8 blink = (vblank_ticks >> 3) & 1;

    for (i = 0; i < MAP_TILES_CNT * 16; i++) minimap_buf[i] = 0;

    for (my = 0; my < MAP_H; my++) {
        int ty = my >> 3;           /* Tile row (0..4) */
        int py_in_tile = my & 7;    /* Pixel row inside tile (0..7) */
        for (mx = 0; mx < MAP_W; mx++) {
            u8 tile = flat_map[(my << 6) | mx];
            u8 col = 0;
            if (mx == pmx && my == pmy) {
                col = blink ? 15 : 8; /* Blinking player dot */
            } else if (tile == TILE_WALL || tile == TILE_DIAG_NE || tile == TILE_DIAG_NW) {
                col = 11;             /* Walls */
            } else if (tile == TILE_DOOR) {
                col = 14;             /* Doors */
            } else if (tile >= TILE_STEP_1 && tile <= TILE_PODIUM) {
                col = 5;              /* Dark steps and podium */
            }
            if (col) {
                int tx = mx >> 3;           /* Tile column (0..7) */
                int px_in_tile = mx & 7;    /* Pixel X inside tile (0..7) */
                u8 *tile_ptr = (u8 *)&minimap_buf[(ty * MAP_TILES_X + tx) * 16];
                u8 *dst = &tile_ptr[(py_in_tile << 2) + (px_in_tile >> 1)];
                if (px_in_tile & 1) *dst = (*dst & 0xf0) | col;
                else                *dst = (*dst & 0x0f) | (col << 4);
            }
        }
    }

    vram(MAP_TILE_BASE * 32);
    for (i = 0; i < MAP_TILES_CNT * 16; i++) DATA = minimap_buf[i];
}

static int blocked(int px, int py, int cur_z) {
    int mx = px >> 8;
    int my = py >> 8;
    u8 tile;
    int target_z;

    if (mx < 0 || mx >= MAP_W || my < 0 || my >= MAP_H) return 1;
    tile = flat_map[(my << 6) | mx];

    if (tile == TILE_WALL || tile == TILE_DOOR) return 1;

    if (tile == TILE_DIAG_NE) {
        int lx = px & 255;
        int ly = py & 255;
        int diff = (lx + ly) - 256;
        if (diff < 0) diff = -diff;
        if (diff <= 32) return 1;
        return 0;
    }
    if (tile == TILE_DIAG_NW) {
        int lx = px & 255;
        int ly = py & 255;
        int diff = lx - ly;
        if (diff < 0) diff = -diff;
        if (diff <= 32) return 1;
        return 0;
    }

    target_z = cell_floor_z(tile);
    if (target_z - cur_z > 1) return 1;

    return 0;
}

static u16 pad(void) {
    u16 p;
    DATA8 = 0x40; __asm__ volatile ("nop\n\tnop\n\tnop");
    p = (u8)~DATA8 & 0x0f; /* D-pad bits only: Up, Down, Left, Right */
    return p;
}

static void init(void) {
    static const u8 regs[24]={4,0x14,0x30,0,7,0x78,0,0,0,0,0,0,0x81,0x37,0,2,1,0,0,0,0,0,0,0};
    static const u16 face_pal[16] = {
        0x0000, 0x0000, 0x0222, 0x0244, 0x0248, 0x0268, 0x0666, 0x046a, 0x048c, 0x0888, 0x06ae, 0x0ace, 0x0444, 0x0666, 0x0888, 0x0aaa
    };
    int i, x, y;

    for (y = 0; y < MAP_H; y++)
        for (x = 0; x < MAP_W; x++)
            flat_map[(y << 6) | x] = doom_map[y][x];

    for (i = 0; i < HALF_H; i++)
        row_byte_offset[i] = (i >> 1) * COLS * 32 + (i & 1) * 16;

    for (i = 0; i < 24; i++) reg(i, regs[i]);
    vram(0); for (i = 0; i < 32768; i++) DATA = 0;

    /* Palette 0 (CRAM 0..15): Sky, floor, grayscale */
    cram(); DATA = 0; DATA = 0x0644; DATA = 0x0246;
    for (i = 0; i < 13; i++) { int v = (i * 7 + 6) / 12; DATA = (v << 9) | (v << 5) | (v << 1); }

    /* Palette 1 (CRAM 16..31): 1:1 Doomguy mugshot colors + frame bevels */
    for (i = 0; i < 16; i++) DATA = face_pal[i];

    {
        static const u8 glyphs[13][7]={
          {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},
          {14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
          {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
          {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
          {14,17,17,14,17,17,14},{14,17,17,15,1,1,14},
          {31,16,16,30,16,16,16},{30,17,17,30,16,16,16},
          {15,16,16,14,1,1,30}};
        vram(FONT_TILE_BASE * 32);
        for (i = 0; i < 13; i++) for (y = 0; y < 8; y++) {
            u16 a = 0, b = 0; u8 bits = y < 7 ? glyphs[i][y] : 0;
            for (x = 0; x < 4; x++) a = (a << 4) | ((bits & (16 >> x)) ? 15 : 0);
            for (x = 4; x < 8; x++) b = (b << 4) | ((x == 4 && (bits & 1)) ? 15 : 0);
            DATA = a; DATA = b;
        }
    }

    init_status_bar();

    vram(0xc000);
    for (y = 0; y < 32; y++) for (x = 0; x < 64; x++) {
        u16 tile = 0;
        /* 8x5 tile minimap in the top-left corner (x=0..7, y=0..4) */
        if (y < MAP_TILES_Y && x < MAP_TILES_X) {
            tile = MAP_TILE_BASE + y * MAP_TILES_X + x;
        }
        /* Centered 28x18 tile 3D viewport (x=6..33, y=5..22) */
        if (y >= 5 && y < 23 && x >= VIEW_X && x < VIEW_X + COLS) {
            tile = 1 + (y - 5) * COLS + (x - VIEW_X);
        }
        /* 28x4 tile Doom status bar directly below the 3D viewport (x=6..33, y=23..26) */
        if (y >= 23 && y < 23 + SBAR_TILES_Y && x >= VIEW_X && x < VIEW_X + SBAR_TILES_X) {
            int sbar_tx = x - VIEW_X;
            tile = SBAR_TILE_BASE + (y - 23) * SBAR_TILES_X + sbar_tx;
            /* Assign Palette 1 (bit 13) to the 4x4 mugshot tile block (tx=12..15) */
            if (sbar_tx >= 12 && sbar_tx <= 15) {
                tile |= (1 << 13);
            }
        }
        /* FPS counter to the right of the minimap (x=9..14, y=0) */
        if (y == 0 && x >= 9 && x <= 11) tile = FONT_TILE_BASE + 10 + (x - 9);
        if (y == 0 && (x == 13 || x == 14)) tile = FONT_TILE_BASE;
        DATA = tile;
    }

    PADCTRL = 0x40; DATA8 = 0x40;
    reg(1, 0x74);
    __asm__ volatile ("move.w #0x2000,%%sr" ::: "cc", "memory");
}

static void render(int px, int py, int angle, int player_z) {
    int c;
    short dx = sintab[(angle + 64) & 255];
    short dy = sintab[angle & 255];
    u8 p_frac_x = px & 255;
    u8 p_frac_y = py & 255;
    int start_mx = px >> 8;
    int start_my = py >> 8;

    clear_sky_floor();

    for (c = 0; c < RAYS; c++) {
        short plane = ray_plane[c];
        short rx = dx - (muls16(dy, plane) >> 6);
        short ry = dy + (muls16(dx, plane) >> 6);
        int mx = start_mx, my = start_my;
        int sx, sy, step_idx_x, step_idx_y;
        unsigned ax, ay;
        s32 ddx, ddy, tx, ty;
        s32 dist = 0, prev_dist = 0;
        int side = 0, texx = 0;
        int cur_floor = player_z;
        int bottom_clip = HALF_H - 1;
        u8 *out = (u8 *)bitmap + ((unsigned)c >> 2) * 32 + (c & 3);
        int map_idx = (my << 6) | mx;

        if (rx < 0) { sx = -1; step_idx_x = -1;     ax = -rx; }
        else        { sx =  1; step_idx_x =  1;     ax =  rx; }

        if (ry < 0) { sy = -1; step_idx_y = -MAP_W; ay = -ry; }
        else        { sy =  1; step_idx_y =  MAP_W; ay =  ry; }

        ddx = ax ? reciprocal[ax] : 0x7fffff;
        ddy = ay ? reciprocal[ay] : 0x7fffff;

        tx = ax ? ((u32)(u16)ddx * (u16)(sx < 0 ? p_frac_x : 256 - p_frac_x)) >> 8 : 0x7fffff;
        ty = ay ? ((u32)(u16)ddy * (u16)(sy < 0 ? p_frac_y : 256 - p_frac_y)) >> 8 : 0x7fffff;

        for (;;) {
            u8 tile;
            prev_dist = dist;
            if (tx < ty) {
                dist = tx;
                tx += ddx;
                mx += sx;
                map_idx += step_idx_x;
                side = 0;
            } else {
                dist = ty;
                ty += ddy;
                my += sy;
                map_idx += step_idx_y;
                side = 1;
            }

            /* Darken horizontal step floor surface before entering the next cell */
            if (cur_floor > 0 && bottom_clip >= (HALF_H >> 1)) {
                s32 sdist = dist < 16 ? 16 : dist;
                int h = sdist > 9000 ? 1 : wall_height[sdist];
                int eye_offset = (muls16((short)player_z, (short)h) * 43) >> 8;
                int wall_bot = ((HALF_H + h) >> 1) + eye_offset;
                int floor_y = wall_bot - ((muls16((short)cur_floor, (short)h) * 43) >> 8);
                int min_y = HALF_H >> 1;
                if (floor_y < min_y) floor_y = min_y;
                if (floor_y <= bottom_clip) {
                    fill_solid_span(out, step_floor_shade(cur_floor), floor_y, bottom_clip);
                    bottom_clip = floor_y - 1;
                    if (bottom_clip < 0) goto ray_done;
                }
            }

            tile = flat_map[map_idx];
            if (tile == TILE_EMPTY && cur_floor == 0) continue;

            if (tile == TILE_WALL || tile == TILE_DOOR) {
                if (dist < 16) dist = 16;
                texx = ((side ? px + ((s32)dist * rx >> 8)
                              : py + ((s32)dist * ry >> 8)) & 255) >> 2;
                break;
            }

            if (tile == TILE_DIAG_NE) {
                s32 hx = px + ((s32)dist * rx >> 8);
                s32 hy = py + ((s32)dist * ry >> 8);
                int lx = hx - (mx << 8);
                int ly = hy - (my << 8);
                int denom = rx + ry;
                int abs_d = denom < 0 ? -denom : denom;
                if (abs_d > 2) {
                    s32 num = (s32)(256 - (lx + ly)) << 8;
                    s32 t_diag = num / denom;
                    s32 next_dist = (tx < ty) ? tx : ty;
                    s32 hit_dist = dist + t_diag;
                    if (hit_dist >= prev_dist && hit_dist <= next_dist) {
                        int hit_lx;
                        dist = hit_dist < 16 ? 16 : hit_dist;
                        hit_lx = (px + ((s32)dist * rx >> 8)) - (mx << 8);
                        if (hit_lx < 0) hit_lx = 0;
                        if (hit_lx > 255) hit_lx = 255;
                        texx = hit_lx >> 2;
                        side = 0;
                        break;
                    }
                }
                continue;
            }

            if (tile == TILE_DIAG_NW) {
                s32 hx = px + ((s32)dist * rx >> 8);
                s32 hy = py + ((s32)dist * ry >> 8);
                int lx = hx - (mx << 8);
                int ly = hy - (my << 8);
                int denom = rx - ry;
                int abs_d = denom < 0 ? -denom : denom;
                if (abs_d > 2) {
                    s32 num = (s32)(ly - lx) << 8;
                    s32 t_diag = num / denom;
                    s32 next_dist = (tx < ty) ? tx : ty;
                    s32 hit_dist = dist + t_diag;
                    if (hit_dist >= prev_dist && hit_dist <= next_dist) {
                        int hit_lx;
                        dist = hit_dist < 16 ? 16 : hit_dist;
                        hit_lx = (px + ((s32)dist * rx >> 8)) - (mx << 8);
                        if (hit_lx < 0) hit_lx = 0;
                        if (hit_lx > 255) hit_lx = 255;
                        texx = hit_lx >> 2;
                        side = 1;
                        break;
                    }
                }
                continue;
            }

            /* Step transitions: draw solid light-grey vertical riser when stepping up,
               and always update cur_floor so stepping down clears step floor shading */
            {
                int new_floor = cell_floor_z(tile);
                if (new_floor >= 0 && new_floor != cur_floor) {
                    if (new_floor > cur_floor) {
                        s32 sdist = dist < 16 ? 16 : dist;
                        int h = sdist > 9000 ? 1 : wall_height[sdist];
                        int eye_offset = (muls16((short)player_z, (short)h) * 43) >> 8;
                        int wall_bot = ((HALF_H + h) >> 1) + eye_offset;
                        int step_top = wall_bot - ((muls16((short)new_floor, (short)h) * 43) >> 8);
                        int step_bot = wall_bot - ((muls16((short)cur_floor, (short)h) * 43) >> 8);

                        if (step_bot > bottom_clip) step_bot = bottom_clip;
                        if (step_top <= step_bot) {
                            fill_solid_span(out, step_riser_shade(new_floor, side), step_top, step_bot);
                            bottom_clip = step_top - 1;
                        }
                        if (bottom_clip < 0) goto ray_done;
                    }
                    cur_floor = new_floor;
                }
            }
        }

        {
            int height = dist > 9000 ? 1 : wall_height[dist];
            u16 step = texture_step[height];
            const u8 *tex = (dist > 768 ? packed_texture_1 : packed_texture_0) + (texx << 5);

            if (player_z == 0 && bottom_clip == HALF_H - 1 && height <= HALF_H) {
                draw_strip_asm(out, tex, 0, step, height);
            } else {
                int eye_offset = (muls16((short)player_z, (short)height) * 43) >> 8;
                int y0 = ((HALF_H - height) >> 1) + eye_offset;
                int y1 = ((HALF_H + height) >> 1) + eye_offset - 1;
                if (y1 > bottom_clip) y1 = bottom_clip;
                if (y0 <= y1) {
                    draw_span(out, tex, y0, y1, 0, step);
                }
            }
        }
        ray_done:;
    }
}

static void present(int px, int py) {
    u32 source = (u32)bitmap >> 1;
    while (CTRL & 8) {}
    while (!(CTRL & 8)) {}
    reg(19, (COLS * ROWS * 16) & 255);
    reg(20, (COLS * ROWS * 16) >> 8);
    reg(21, source & 255);
    reg(22, (source >> 8) & 255);
    reg(23, (source >> 16) & 127);
    CTRL = 0x4020; CTRL = 0x0080;

    update_minimap(px, py);

    vram(0xc000 + 26); /* x = 13 (13 * 2 bytes = 26) */
    DATA = FONT_TILE_BASE + div16(shown_fps, 10);
    DATA = FONT_TILE_BASE + mod16(shown_fps, 10);
}

void game_main(void) {
    int px = MAP_START_X;
    int py = MAP_START_Y;
    int angle = MAP_START_ANG;
    int player_z = 0;
    int face_dir = 0;
    u16 start, frames = 0;
    u16 hz = (*(volatile u8 *)0xa10001 & 0x40) ? 50 : 60;

    init();
    start = vblank_ticks;

    for (;;) {
        u16 p = pad();
        int dx = 0, dy = 0;
        int new_face = 0;
        int cur_z = cell_floor_z(flat_map[((py >> 8) << 6) | (px >> 8)]);
        if (cur_z >= 0) player_z = cur_z;

        if (p & 4) { angle = (angle - 2) & 255; new_face = -1; }
        if (p & 8) { angle = (angle + 2) & 255; new_face = 1; }
        if (p & 1) { dx = sintab[(angle + 64) & 255] >> 4; dy = sintab[angle] >> 4; }
        if (p & 2) { dx = -(sintab[(angle + 64) & 255] >> 4); dy = -(sintab[angle] >> 4); }

        if (dx && !blocked(px + dx + (dx > 0 ? 64 : -64), py, player_z)) px += dx;
        if (dy && !blocked(px, py + dy + (dy > 0 ? 64 : -64), player_z)) py += dy;

        render(px, py, angle, player_z);
        present(px, py);
        if (new_face != face_dir) {
            face_dir = new_face;
            sbar_draw_mugshot(face_dir);
            upload_sbar_mugshot_tiles();
        }
        frames++;

        {
            u16 now = vblank_ticks, elapsed = now - start;
            if (elapsed >= hz) {
                u32 value = ((u32)frames * hz + elapsed / 2) / elapsed;
                shown_fps = value > 99 ? 99 : (u16)value;
                frames = 0;
                start = now;
            }
        }
    }
}

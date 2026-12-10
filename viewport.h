/* Portal viewport: each byte is two equal horizontal pixels, one scanline. */
#ifndef VIEWPORT_H
#define VIEWPORT_H
#define COLS 20
#define ROWS 13
#define RAYS 80
#define HALF_H 104
#define VIEW_X 10
#define VIEW_Y 5
/* Keep the existing 224-pixel status bar centered, directly below the view. */
#define SBAR_VIEW_X 6
#define SBAR_VIEW_Y (VIEW_Y + ROWS)
/* First unused scanline after the HUD. Keep at least 48 lines before VBlank;
   8320 bytes take about 41 blanked H40 scanlines at 205 bytes/line. */
#define PORTAL_BLANK_LINE ((SBAR_VIEW_Y + 4) * 8)
#if PORTAL_BLANK_LINE > 176 || COLS * ROWS * 32 > 8320
#error "Revalidate extended-blank DMA timing for this viewport"
#endif
/* Match physical X/Y scale with horizontal x2 and vertical x1 sampling.
   Old 18000 at 112 doubled rows -> 18000 * (80/112) * 2. */
#define PORTAL_HEIGHT_SCALE 25714
#define PORTAL_MAX_HEIGHT (PORTAL_HEIGHT_SCALE / 16)
#endif

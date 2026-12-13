#ifndef RI_SMOOTH_H
#define RI_SMOOTH_H
#include <stdint.h>

/* Motion interpolation ("smooth motion: interpolate").
   During play the game redraws its playfield every update (every 2nd frame): 168 background lines
   copied from a clean background store, then sprites drawn with masked blits. We capture those draw
   calls per update and rebuild the playfield ourselves at any moment between two updates: background
   slid by a fraction of a line, sprites moved part-way, at S times the original resolution.
   Purely an observer: the game itself is never changed. */

#define SM_MAXSPR 96
#define SM_MAXROWS 256

typedef struct { int16_t row, x; uint8_t plane, bit; } SmWrite;   /* one masked pixel write into one bitplane */
typedef struct {
    int x, y, w, h;          /* bounding box (unwrapped screen-buffer pixels) - used for matching and motion */
    SmWrite *wr; int nwr;    /* exactly what the blitter wrote, in order (row, x, plane), including edge wrap */
    int residual;            /* 1 = drawn by the CPU (found by comparing with memory), refreshed every frame */
    /* the source graphic, for HD art replacement (see hdpack.h): gkey = hash of its pixels (0 = not
       replaceable), placed at unwrapped gx, gy, size gw x gh. Blitter objects: read from ga (mask) and gb[4]. */
    uint64_t gkey; int gx, gy, gw, gh;
    uint32_t ga, gb[4]; int gamod, gbmod; uint16_t gafwm, galwm;
} SmSprite;

typedef struct {
    int valid, frame;        /* frame in which it was drawn (visible from frame+1) */
    int woff;                /* display window: buffer row = (screen line + woff) mod nrows; -1 = not seen yet */
    int nrows;
    uint32_t dst[SM_MAXROWS], src[SM_MAXROWS];   /* playfield row: destination line address <- source line */
    uint8_t bg[SM_MAXROWS][160];                 /* the background lines as copied (the store changes later) */
    int nspr;
    SmSprite spr[SM_MAXSPR];
} SmUpdate;

void smooth_reset(void);
void smooth_spec_begin(void);   /* run-ahead: start a speculative copy of the capture history and use it */
void smooth_use(int spec);       /* 1 = use the speculative copy (for drawing), 0 = the real one */
void smooth_blit(int con0, int con1, int w, int h, uint32_t apt, uint32_t bpt, uint32_t cpt, uint32_t dpt,
                 int amod, int bmod, int cmod, int dmod, uint32_t afwm, uint32_t alwm);   /* from the blitter */
void smooth_frame_end(int frame);                        /* at vertical blank */
const SmUpdate *smooth_update(int which);                /* 0 = latest, 1 = previous */

/* Compose the playfield rows of the latest update, interpolated from the previous one by phase (0..1),
   at scale S. out: rows*S x 320*S indices (0xff = no playfield here). Returns 1 if interpolation data
   is available (two consecutive full updates), else 0. */
int smooth_compose(double phase, int S, uint8_t *out);

/* Exactness check: compose the latest update at phase 1, scale 1, and compare every playfield pixel with
   what the game actually drew in memory. Returns number of differing pixels (or -1 if no update). */
long smooth_selftest(void);

extern int SM_HD;   /* pixel-art upscaling of background and objects when S == 4: 0 none, 1 Scale4x, 2 Eagle */
extern int SM_PACK_FRAME;
extern long SM_AUTO_BUDGET;      /* automatic HD art made per picture (work units; huge = all at once) */   /* frame number written into the HD dump index */
int smooth_render_hires(double now_frames, int S, const uint8_t *rgb1x, uint8_t *out_rgb);   /* now < 0: exact */
#endif

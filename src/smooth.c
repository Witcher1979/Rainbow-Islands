/* Motion interpolation: capture the game's per-update draw calls and recompose the playfield in between
   updates (see smooth.h). */
#include "smooth.h"
#include "m68k_rt.h"
#include "amiga.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

typedef struct { int con0, con1, w, h; uint32_t a, b, c, d; int amod, bmod, cmod, dmod; uint32_t afwm, alwm; } Blit;
static Blit cur[2048]; static int ncur;
static uint8_t curline[2048][160];   /* for background line copies: the source line as it was when copied */
static SmUpdate upd_real[3], upd_spec[3];   /* [0] latest, [1] previous, [2] the one before */
static SmUpdate *upd = upd_real;            /* run-ahead: the speculative frame works on its own copy */
static struct { int frame, woff; } woff_tab[64];   /* display window seen per update (survives copies) */

static void free_set(SmUpdate *set) {
    for (int k = 0; k < 3; k++) { for (int i = 0; i < set[k].nspr; i++) free(set[k].spr[i].wr); set[k].nspr = 0; }
}
void smooth_spec_begin(void) {          /* copy the real history into the speculative one and switch to it */
    free_set(upd_spec);
    for (int k = 0; k < 3; k++) {
        upd_spec[k] = upd_real[k];
        for (int i = 0; i < upd_spec[k].nspr; i++) {
            SmSprite *sp = &upd_spec[k].spr[i];
            SmWrite *w = malloc(sizeof(SmWrite) * (size_t)(sp->nwr ? sp->nwr : 1));
            memcpy(w, upd_real[k].spr[i].wr, sizeof(SmWrite) * (size_t)sp->nwr); sp->wr = w;
        }
    }
    upd = upd_spec;
}
void smooth_use(int spec) { upd = spec ? upd_spec : upd_real; }

void smooth_reset(void) {
    free_set(upd_real); free_set(upd_spec); memset(upd_real, 0, sizeof upd_real); memset(upd_spec, 0, sizeof upd_spec); upd = upd_real;
    ncur = 0;
}

void smooth_blit(int con0, int con1, int w, int h, uint32_t apt, uint32_t bpt, uint32_t cpt, uint32_t dpt,
                 int amod, int bmod, int cmod, int dmod, uint32_t afwm, uint32_t alwm) {
    if (ncur >= 2048) return;
    Blit *b = &cur[ncur++];
    b->con0 = con0; b->con1 = con1; b->w = w; b->h = h; b->a = apt; b->b = bpt; b->c = cpt; b->d = dpt;
    b->amod = amod; b->bmod = bmod; b->cmod = cmod; b->dmod = dmod; b->afwm = afwm; b->alwm = alwm;
    if ((con0 & 0xff) == 0xf0 && w == 40 && h == 2)
        for (int i = 0; i < 160; i++) curline[ncur - 1][i] = MEM[(apt + (uint32_t)i) & 0x7ffff];
}

static uint32_t rdw(uint32_t a) { a &= 0x7fffe; return (uint32_t)(MEM[a] << 8 | MEM[a + 1]); }

/* row index (into u->dst) and byte offset for a destination address, or -1 */
static int locate(const SmUpdate *u, uint32_t d, int *xbyte) {
    if (!u->nrows) return -1;
    int64_t off = (int64_t)d - (int64_t)u->dst[0];
    if (off >= 0) {
        int r = (int)(off / 160);
        if (r < u->nrows && u->dst[r] <= d && d < u->dst[r] + 40) { *xbyte = (int)(d - u->dst[r]); return r; }
    }
    for (int r = 0; r < u->nrows; r++) if (u->dst[r] <= d && d < u->dst[r] + 40) { *xbyte = (int)(d - u->dst[r]); return r; }
    return -1;
}

/* simulate one cookie-cut plane blit (ascending mode, as the game uses) and record every masked pixel it writes,
   at its real position: row / bitplane / x derived from the destination address (so edge wrap is exact) */
static void plane_writes(const Blit *b, uint32_t base, int nrows, SmWrite **wr, int *n, int *cap,
                         int ux0, int uy0, int *bx0, int *by0, int *bx1, int *by1) {
    int ash = b->con0 >> 12, bsh = b->con1 >> 12;
    uint32_t apt = b->a & 0x7fffe, bpt = b->b & 0x7fffe, dpt = b->d & 0x7fffe, preva = 0, prevb = 0;
    for (int y = 0; y < b->h; y++) {
        for (int x = 0; x < b->w; x++) {
            uint32_t a = rdw(apt), bn = rdw(bpt); apt += 2; bpt += 2;
            if (x == 0) a &= b->afwm;
            if (x == b->w - 1) a &= b->alwm;
            uint32_t av = (((preva << 16) | a) >> ash) & 0xffff, bv = (((prevb << 16) | bn) >> bsh) & 0xffff;
            preva = a; prevb = bn;
            if (av) {
                int64_t off = (int64_t)(dpt + 2u * (uint32_t)x) - (int64_t)base;     /* byte offset into the playfield */
                for (int i = 0; i < 16; i++) {
                    if (!((av >> (15 - i)) & 1)) continue;
                    int64_t bitpos = off * 8 + i;
                    if (bitpos < 0) continue;
                    int row = (int)(bitpos / 1280), rem = (int)(bitpos % 1280);
                    if (row >= nrows) continue;
                    if (*n >= *cap) { *cap = *cap ? *cap * 2 : 1024; *wr = realloc(*wr, sizeof(SmWrite) * (size_t)*cap); }
                    SmWrite *w = &(*wr)[(*n)++];
                    w->row = (int16_t)row; w->plane = (uint8_t)(rem / 320); w->x = (int16_t)(rem % 320);
                    w->bit = (uint8_t)((bv >> (15 - i)) & 1);
                    int ux = ux0 + x * 16 + i, uy = uy0 + y;                   /* unwrapped position for geometry */
                    if (ux < *bx0) *bx0 = ux; if (ux > *bx1) *bx1 = ux; if (uy < *by0) *by0 = uy; if (uy > *by1) *by1 = uy;
                }
            }
        }
        apt = (apt + (uint32_t)b->amod) & 0x7fffe; bpt = (bpt + (uint32_t)b->bmod) & 0x7fffe;
        dpt = (dpt + 2u * (uint32_t)b->w + (uint32_t)b->dmod) & 0x7fffe;
    }
}

static int compose_update(const SmUpdate *n, const SmUpdate *p, double phase, int S, uint8_t *out);
static void decode_line(uint32_t addr, uint8_t *out);
long SM_RESIDUAL_PIXELS, SM_RESIDUAL_OBJECTS;

/* Pixels the CPU drew directly (not via the blitter): compare our rebuild with memory and turn each connected
   group of unexplained pixels into an extra object with exact values, so it is reproduced and can be moved too. */
static void add_residuals(SmUpdate *u) {
    if (!u->nrows || u->nspr >= SM_MAXSPR) return;
    int R = u->nrows;
    uint8_t *img = malloc((size_t)R * 320), *mem = malloc((size_t)R * 320), *seen = calloc((size_t)R * 320, 1);
    compose_update(u, NULL, 1.0, 1, img);
    for (int r = 0; r < R; r++) decode_line(u->dst[r], mem + r * 320);
    int *stack = malloc(sizeof(int) * (size_t)R * 320);
    for (int i0 = 0; i0 < R * 320 && u->nspr < SM_MAXSPR; i0++) {
        if (seen[i0] || img[i0] == mem[i0]) continue;
        SmSprite s; memset(&s, 0, sizeof s); int cap = 0, sp = 0;
        int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
        stack[sp++] = i0; seen[i0] = 1;
        while (sp) {
            int k = stack[--sp], r = k / 320, x = k % 320;
            for (int pl = 0; pl < 4; pl++) {
                if (s.nwr >= cap) { cap = cap ? cap * 2 : 256; s.wr = realloc(s.wr, sizeof(SmWrite) * (size_t)cap); }
                SmWrite *w = &s.wr[s.nwr++]; w->row = (int16_t)r; w->x = (int16_t)x; w->plane = (uint8_t)pl; w->bit = (uint8_t)((mem[k] >> pl) & 1);
            }
            if (x < x0) x0 = x; if (x > x1) x1 = x; if (r < y0) y0 = r; if (r > y1) y1 = r;
            SM_RESIDUAL_PIXELS++;
            for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) {        /* group pixels up to 2 apart */
                int rr = r + dy, xx = x + dx;
                if (rr < 0 || rr >= R || xx < 0 || xx >= 320) continue;
                int kk = rr * 320 + xx;
                if (!seen[kk] && img[kk] != mem[kk]) { seen[kk] = 1; stack[sp++] = kk; }
            }
        }
        s.x = x0; s.y = y0; s.w = x1 - x0 + 1; s.h = y1 - y0 + 1; s.residual = 1;
        u->spr[u->nspr++] = s; SM_RESIDUAL_OBJECTS++;
    }
    free(stack); free(img); free(mem); free(seen);
}

static void finalize(int frame) {
    static SmUpdate u; memset(&u, 0, sizeof u);
    static int lineidx[SM_MAXROWS];
    u.frame = frame;
    /* background: full-line copies (A->D, 40 words x 2 rows, contiguous 160 bytes) */
    for (int i = 0; i < ncur; i++) {
        Blit *b = &cur[i];
        if ((b->con0 & 0xff) == 0xf0 && (b->con0 & 0x0900) == 0x0900 && b->w == 40 && b->h == 2 && b->dmod == 0 && b->amod == 0 && u.nrows < SM_MAXROWS) {
            u.dst[u.nrows] = b->d & 0x7fffe; u.src[u.nrows] = b->a & 0x7fffe; lineidx[u.nrows] = i; u.nrows++;
        }
    }
    /* keep rows sorted by destination (they are drawn top to bottom already, this is just a safeguard) */
    for (int i = 1; i < u.nrows; i++) for (int j = i; j > 0 && u.dst[j] < u.dst[j - 1]; j--) {
        uint32_t t = u.dst[j]; u.dst[j] = u.dst[j - 1]; u.dst[j - 1] = t; t = u.src[j]; u.src[j] = u.src[j - 1]; u.src[j - 1] = t;
        int ti = lineidx[j]; lineidx[j] = lineidx[j - 1]; lineidx[j - 1] = ti;
    }
    for (int r = 0; r < u.nrows; r++) memcpy(u.bg[r], curline[lineidx[r]], 160);
    /* the playfield rows must be one contiguous block of 160-byte lines for address -> row mapping */
    for (int r = 1; r < u.nrows; r++) if (u.dst[r] != u.dst[0] + 160u * (uint32_t)r) { u.nrows = 0; break; }
    /* sprites: masked cookie-cut blits (minterm $CA, ABCD), one per bitplane, grouped by shared mask */
    for (int i = 0; i < ncur && u.nspr < SM_MAXSPR && u.nrows;) {
        Blit *b = &cur[i];
        if ((b->con0 & 0xff) != 0xca || (b->con0 & 0x0f00) != 0x0f00) { i++; continue; }
        int n = 1;
        while (i + n < ncur && n < 4) {
            Blit *c = &cur[i + n];
            if ((c->con0 & 0xff) != 0xca || c->a != b->a || c->w != b->w || c->h != b->h || c->d != b->d + 40u * (uint32_t)n) break;
            n++;
        }
        /* unwrapped position of plane 0: row and x (may be negative at the left edge) */
        int64_t off0 = (int64_t)(b->d & 0x7fffe) - (int64_t)u.dst[0];
        int64_t rowf = off0 >= 0 ? off0 / 160 : -((-off0 + 159) / 160);
        int uy0 = (int)rowf, ux0 = (int)((off0 - rowf * 160) * 8);
        if (ux0 >= 160 * 8 - 64) { uy0++; ux0 -= 1280; }       /* just before the next row: a left-edge sprite */
        SmSprite s; memset(&s, 0, sizeof s);
        int cap = 0, bx0 = 1 << 20, by0 = 1 << 20, bx1 = -(1 << 20), by1 = -(1 << 20);
        for (int p = 0; p < n; p++) plane_writes(&cur[i + p], u.dst[0], u.nrows, &s.wr, &s.nwr, &cap, ux0, uy0, &bx0, &by0, &bx1, &by1);
        if (s.nwr) { s.x = bx0; s.y = by0; s.w = bx1 - bx0 + 1; s.h = by1 - by0 + 1; u.spr[u.nspr++] = s; }
        else free(s.wr);
        i += n;
    }
    if (u.nrows >= 100) add_residuals(&u);
    for (int i = 0; i < upd[2].nspr; i++) free(upd[2].spr[i].wr);
    upd[2] = upd[1];
    upd[1] = upd[0];
    u.woff = -1;
    upd[0] = u;
    upd[0].valid = u.nrows >= 100;               /* a full playfield redraw */
}

static Blit last[2048]; static int nlast;
/* The game also draws some objects with the CPU straight into the buffer on show, on the in-between frame.
   Re-capture CPU-drawn objects of the latest update every frame (dropping the previous ones first). */
static void refresh_residuals(SmUpdate *u) {
    int k = 0;
    for (int i = 0; i < u->nspr; i++) { if (u->spr[i].residual) free(u->spr[i].wr); else u->spr[k++] = u->spr[i]; }
    u->nspr = k;
    add_residuals(u);
}
void smooth_frame_end(int frame) {
    if (ncur > 0) {
        memcpy(last, cur, sizeof(Blit) * (size_t)ncur); nlast = ncur; finalize(frame);
        if (upd[1].valid) refresh_residuals(&upd[1]);   /* its buffer was on screen this frame and may have been drawn on */
    }
    else if (upd[0].valid) refresh_residuals(&upd[0]);
    ncur = 0;
}

const SmUpdate *smooth_update(int which) { return &upd[which < 0 ? 0 : which > 2 ? 2 : which]; }

/* decode one 320-pixel interleaved line (4 planes, 40 bytes each) into colour indices */
static void decode_line(uint32_t addr, uint8_t *out) {
    for (int x = 0; x < 320; x++) {
        int v = 0;
        for (int p = 0; p < 4; p++) { uint32_t a = (addr + (uint32_t)p * 40 + (uint32_t)(x >> 3)) & 0x7ffff; v |= ((MEM[a] >> (7 - (x & 7))) & 1) << p; }
        out[x] = (uint8_t)v;
    }
}

static void decode_bytes(const uint8_t *b, uint8_t *out) {
    for (int x = 0; x < 320; x++) {
        int v = 0, sh = 7 - (x & 7), o = x >> 3;
        v = ((b[o] >> sh) & 1) | ((b[40 + o] >> sh) & 1) << 1 | ((b[80 + o] >> sh) & 1) << 2 | ((b[120 + o] >> sh) & 1) << 3;
        out[x] = (uint8_t)v;
    }
}

/* scroll between two updates, in lines: the shift d for which a's background row q equals b's row q + d
   for the most rows (the game scrolls by redrawing its background store, so compare the pictures) */
static int scroll_delta(const SmUpdate *a, const SmUpdate *b) {
    static const SmUpdate *ca, *cb; static int cfa = -1, cfb = -1, cres;
    if (ca == a && cb == b && cfa == a->frame && cfb == b->frame) return cres;
    int best = 0, bestn = -1;
    for (int k = 0; k <= 48; k++) {
        int d = (k & 1) ? -(k + 1) / 2 : k / 2;          /* 0, -1, 1, -2, 2 ... so ties prefer small shifts */
        int n = 0;
        for (int q = 0; q < a->nrows; q++) { int qb = q + d; if (qb >= 0 && qb < b->nrows && !memcmp(a->bg[q], b->bg[qb], 160)) n++; }
        if (n > bestn) { bestn = n; best = d; }
    }
    if (bestn < a->nrows / 2) best = 0;                  /* no clear scroll: a scene change */
    ca = a; cb = b; cfa = a->frame; cfb = b->frame; cres = best;
    return best;
}

/* source address for "background row q" of update N (q may lie outside 0..nrows-1 when sliding) */
static const uint8_t *bg_row(const SmUpdate *n, const SmUpdate *p, int dy, int q) {
    if (!p) p = n;
    if (q >= 0 && q < n->nrows) return n->bg[q];
    int qp = q + dy;                                  /* the same background line in the previous update */
    if (qp >= 0 && qp < p->nrows) return p->bg[qp];
    if (q < 0) return n->bg[0];
    return n->bg[n->nrows - 1];
}

/* Scale2x / Scale4x (EPX family): pixel-art upscaling that rounds diagonal edges without blurring or
   inventing colours - every output pixel is a copy of one of the original pixels. */
int SM_HD;
#define SCALE2X_BODY(T)                                                                                   \
    for (int y = 0; y < h; y++) {                                                                         \
        const T *r0 = src + (size_t)(y > 0 ? y - 1 : 0) * w, *r1 = src + (size_t)y * w,                  \
                *r2 = src + (size_t)(y < h - 1 ? y + 1 : h - 1) * w;                                      \
        T *d0 = dst + (size_t)(2 * y) * 2 * w, *d1 = d0 + 2 * w;                                          \
        for (int x = 0; x < w; x++) {                                                                     \
            T B = r0[x], H = r2[x], E = r1[x], D = r1[x > 0 ? x - 1 : 0], F = r1[x < w - 1 ? x + 1 : w - 1]; \
            if (B != H && D != F) {                                                                       \
                d0[2 * x] = D == B ? D : E; d0[2 * x + 1] = B == F ? F : E;                               \
                d1[2 * x] = D == H ? D : E; d1[2 * x + 1] = H == F ? F : E;                               \
            } else d0[2 * x] = d0[2 * x + 1] = d1[2 * x] = d1[2 * x + 1] = E;                             \
        }                                                                                                 \
    }
/* Eagle: a corner takes the colour of its three outer neighbours when they agree (stronger rounding) */
#define EAGLE_BODY(T)                                                                                     \
    for (int y = 0; y < h; y++) {                                                                         \
        int ym = y > 0 ? y - 1 : 0, yp = y < h - 1 ? y + 1 : h - 1;                                       \
        const T *r0 = src + (size_t)ym * w, *r1 = src + (size_t)y * w, *r2 = src + (size_t)yp * w;        \
        T *d0 = dst + (size_t)(2 * y) * 2 * w, *d1 = d0 + 2 * w;                                          \
        for (int x = 0; x < w; x++) {                                                                     \
            int xm = x > 0 ? x - 1 : 0, xp = x < w - 1 ? x + 1 : w - 1;                                   \
            T A = r0[xm], B = r0[x], C = r0[xp], D = r1[xm], E = r1[x], F = r1[xp], G = r2[xm], H = r2[x], I = r2[xp]; \
            d0[2 * x] = (D == A && A == B) ? A : E;  d0[2 * x + 1] = (B == C && C == F) ? C : E;           \
            d1[2 * x] = (D == G && G == H) ? G : E;  d1[2 * x + 1] = (F == I && I == H) ? I : E;           \
        }                                                                                                 \
    }
static void scale2x8(const uint8_t *src, int w, int h, uint8_t *dst) { if (SM_HD == 2) { EAGLE_BODY(uint8_t) } else { SCALE2X_BODY(uint8_t) } }
static void scale2x32(const uint32_t *src, int w, int h, uint32_t *dst) { if (SM_HD == 2) { EAGLE_BODY(uint32_t) } else { SCALE2X_BODY(uint32_t) } }
static void scale4x8(const uint8_t *src, int w, int h, uint8_t *dst) {
    static uint8_t *tmp; static size_t cap; size_t need = (size_t)w * h * 4;
    if (need > cap) { free(tmp); tmp = malloc(need); cap = need; }
    scale2x8(src, w, h, tmp); scale2x8(tmp, 2 * w, 2 * h, dst);
}
/* the whole 1x RGB frame at 4x (for the score bar and screens that are not the playfield) */
static void scale4x_rgb(const uint8_t *rgb, uint8_t *out) {
    static uint32_t a[320 * 256], b[640 * 512], c[1280 * 1024];
    for (int i = 0; i < 320 * 256; i++) a[i] = (uint32_t)rgb[3 * i] << 16 | (uint32_t)rgb[3 * i + 1] << 8 | rgb[3 * i + 2];
    scale2x32(a, 320, 256, b); scale2x32(b, 640, 512, c);
    for (int i = 0; i < 1280 * 1024; i++) { out[3 * i] = (uint8_t)(c[i] >> 16); out[3 * i + 1] = (uint8_t)(c[i] >> 8); out[3 * i + 2] = (uint8_t)c[i]; }
}

static int compose_update(const SmUpdate *n, const SmUpdate *p, double phase, int S, uint8_t *out) {
    int hd = SM_HD && S == 4;
    int ok = p && n->valid && p->valid && n->nrows == p->nrows;
    if (!n->nrows) return 0;
    if (!ok) phase = 1.0;
    if (phase < 0) phase = 0; if (phase > 1) phase = 1;
    int W = 320 * S, H = n->nrows * S;
    int dy = ok ? scroll_delta(n, p) : 0;
    if (!p) p = n;
    static uint8_t line[320];
    /* background: N's rows shifted back by (1 - phase) * dy lines, at 1/S line precision */
    double shift = (1.0 - phase) * dy;
    const uint8_t *cached = NULL;
    if (hd) {               /* background rows (with a margin for sliding) upscaled as one picture */
        enum { M = 40 };
        int R = n->nrows + 2 * M;
        static uint8_t *bg1, *bg4; static size_t cap1;
        if ((size_t)R * 320 > cap1) { free(bg1); free(bg4); cap1 = (size_t)R * 320; bg1 = malloc(cap1); bg4 = malloc(cap1 * 16); }
        for (int q = 0; q < R; q++) decode_bytes(bg_row(n, p, dy, q - M), bg1 + (size_t)q * 320);
        scale4x8(bg1, 320, R, bg4);
        for (int Y = 0; Y < H; Y++) {
            double fq = ((double)Y / S - shift + M) * S;
            int sub = (int)(fq >= 0 ? fq + 1e-6 : fq - 1 + 1e-6);
            if (sub < 0) sub = 0; if (sub >= R * 4) sub = R * 4 - 1;
            memcpy(out + (size_t)Y * W, bg4 + (size_t)sub * W, (size_t)W);
        }
    }
    else for (int Y = 0; Y < H; Y++) {
        double fq = (double)Y / S - shift;
        int q = (int)(fq >= 0 ? fq : fq - 1);         /* floor */
        const uint8_t *addr = bg_row(n, p, dy, q);
        if (addr != cached) { decode_bytes(addr, line); cached = addr; }
        uint8_t *o = out + (size_t)Y * W;
        for (int x = 0; x < 320; x++) { uint8_t v = line[x]; for (int k = 0; k < S; k++) o[x * S + k] = v; }
    }
    /* sprites of N, each moved from its matched position in N-1 */
    int used[SM_MAXSPR] = {0};
    for (int i = 0; i < n->nspr; i++) {
        const SmSprite *s = &n->spr[i];
        double sx = s->x, sy = s->y;
        if (ok && phase < 1.0) {
            int best = -1; double bd = 1e9;
            for (int j = 0; j < p->nspr; j++) {
                const SmSprite *t = &p->spr[j];
                if (used[j] || abs(t->w - s->w) > 12 || abs(t->h - s->h) > 12) continue;
                double ddx = (t->x + t->w / 2.0) - (s->x + s->w / 2.0), ddy = (t->y + t->h / 2.0) - (s->y + s->h / 2.0);
                double d2 = ddx * ddx + ddy * ddy;
                if (d2 < bd) { bd = d2; best = j; }
            }
            if (best >= 0 && bd <= 28.0 * 28.0) {
                used[best] = 1;
                const SmSprite *t = &p->spr[best];
                sx = t->x + (s->x - t->x) * phase;
                sy = t->y + (s->y - t->y) * phase;
            }
        }
        int DX = (int)((sx - s->x) * S + (sx >= s->x ? 0.5 : -0.5)), DY = (int)((sy - s->y) * S + (sy >= s->y ? 0.5 : -0.5));
        if (hd && s->w > 0 && s->h > 0 && s->w <= 400 && s->h <= 300) {
            /* the object as a small picture: per pixel which planes it writes (mask) and their values,
               upscaled, then laid over the background. Writes outside its box (edge wrap) stay as they are. */
            int pw = s->w + 2, ph = s->h + 2;
            static uint8_t *pk, *pk4; static size_t pcap;
            if ((size_t)pw * ph > pcap) { free(pk); free(pk4); pcap = (size_t)pw * ph; pk = malloc(pcap); pk4 = malloc(pcap * 16); }
            memset(pk, 0, (size_t)pw * ph);
            for (int k = 0; k < s->nwr; k++) {
                const SmWrite *w = &s->wr[k];
                int px = w->x - s->x + 1, py = w->row - s->y + 1;
                uint8_t m = (uint8_t)(1u << w->plane), v = w->bit ? m : 0;
                if (px >= 1 && px <= s->w && py >= 1 && py <= s->h) {
                    uint8_t *c = pk + (size_t)py * pw + px;
                    *c = (uint8_t)((*c | (m << 4)) & ~m) | v;          /* high nibble: planes written, low: values */
                } else {
                    for (int yy = 0; yy < S; yy++) {
                        int Y = w->row * S + yy + DY; if (Y < 0 || Y >= H) continue;
                        uint8_t *o = out + (size_t)Y * W;
                        for (int xx = 0; xx < S; xx++) { int X = w->x * S + xx + DX; if (X >= 0 && X < W) o[X] = (uint8_t)((o[X] & ~m) | v); }
                    }
                }
            }
            scale4x8(pk, pw, ph, pk4);
            int ox = (s->x - 1) * 4 + DX, oy = (s->y - 1) * 4 + DY;
            for (int yy = 0; yy < ph * 4; yy++) {
                int Y = oy + yy; if (Y < 0 || Y >= H) continue;
                const uint8_t *src = pk4 + (size_t)yy * pw * 4; uint8_t *o = out + (size_t)Y * W;
                for (int xx = 0; xx < pw * 4; xx++) {
                    uint8_t c = src[xx]; if (!c) continue;
                    int X = ox + xx; if (X < 0 || X >= W) continue;
                    uint8_t m = c >> 4; o[X] = (uint8_t)((o[X] & ~m) | (c & 15));
                }
            }
            continue;
        }
        for (int k = 0; k < s->nwr; k++) {
            const SmWrite *w = &s->wr[k];
            uint8_t m = (uint8_t)(1u << w->plane), v = w->bit ? m : 0;
            for (int yy = 0; yy < S; yy++) {
                int Y = w->row * S + yy + DY; if (Y < 0 || Y >= H) continue;
                uint8_t *o = out + (size_t)Y * W;
                for (int xx = 0; xx < S; xx++) {
                    int X = w->x * S + xx + DX; if (X < 0 || X >= W) continue;
                    o[X] = (uint8_t)((o[X] & ~m) | v);
                }
            }
        }
    }
    return ok;
}

int smooth_compose(double phase, int S, uint8_t *out) { return compose_update(&upd[0], &upd[1], phase, S, out); }

long smooth_selftest(void) {
    SmUpdate *n = &upd[0];
    if (!n->nrows || !n->valid) return -1;          /* only full redraws are ever interpolated */
    uint8_t *img = malloc((size_t)n->nrows * 320);
    smooth_compose(1.0, 1, img);
    long diff = 0; uint8_t line[320]; int x0 = 999, x1 = -1, y0 = 999, y1 = -1;
    for (int r = 0; r < n->nrows; r++) {
        decode_line(n->dst[r], line);
        for (int x = 0; x < 320; x++) if (line[x] != img[r * 320 + x]) {
            diff++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (r < y0) y0 = r; if (r > y1) y1 = r;
        }
    }
    free(img);
    if (diff && getenv("RI_SMOOTH_DEBUG")) {
        fprintf(stderr, "update@%d: %ld px differ in box x %d-%d rows %d-%d; %d rows, %d sprites; blits:", n->frame, diff, x0, x1, y0, y1, n->nrows, n->nspr);
        int counts[256] = {0};
        for (int i = 0; i < nlast; i++) counts[last[i].con0 & 0xff]++;
        for (int i = 0; i < 256; i++) if (counts[i]) fprintf(stderr, " lf%02x:%d", i, counts[i]);
        fprintf(stderr, "\n");
        for (int i = 0; i < nlast; i++) {
            Blit *b = &last[i];
            if ((b->con0 & 0xff) == 0xf0 && b->w == 40 && b->h == 2) continue;
            int xb, row = locate(n, b->d & 0x7fffe, &xb);
            fprintf(stderr, "   blit %d lf%02x use%x w%d h%d a%x b%x d%x dmod%d row %d xb %d ash %d afwm %04x alwm %04x\n", i, b->con0 & 0xff,
                    (b->con0 >> 8) & 15, b->w, b->h, b->a, b->b, b->d, b->dmod, row, row >= 0 ? xb : -1, b->con0 >> 12, b->afwm, b->alwm);
        }
    }
    return diff;
}

/* phase (0..1) of the in-between picture at continuous game time `now` (frames, fractional) */
int SM_SHOWN_BUFFER = -1;      /* which update's buffer the screen shows: 0 latest, 1 previous */
int SM_MIXED_BUFFERS;          /* 1 if this frame showed both buffers (the copper switched part-way down) */
static int wrapmod(int a, int n) { a %= n; return a < 0 ? a + n : a; }

/* Picture at S x resolution for time `now` (in frames, e.g. AM.frame + fraction), or exact when now < 0.
   The original shows each update for two frames, starting the frame after it was drawn. We follow the
   update the screen is actually showing (cur) and move from the one before it (prev) to it while it is
   on screen, so motion is continuous: every object and the scroll position glide between updates.
   Scrolling is the display window moving through the buffer; that is interpolated too. */
int smooth_render_hires(double now, int S, const uint8_t *rgb1x, uint8_t *out) {
    static uint8_t *idx; static size_t idxcap;
    static int rowof[256];
    int W = 320 * S;
    /* 1. which buffer does each screen line show? */
    int shown = -1, mixed = 0, first = -1;
    for (int y = 0; y < 256; y++) {
        rowof[y] = -1;
        uint32_t ptr = DISP_LINE_PTR[y];
        if (!ptr) continue;
        for (int k = 0; k < 2; k++) {
            const SmUpdate *u = &upd[k];
            if (!u->nrows) continue;
            if (ptr >= u->dst[0] && ptr < u->dst[0] + 160u * (uint32_t)u->nrows && (ptr - u->dst[0]) % 160 == 0) {
                rowof[y] = (int)((ptr - u->dst[0]) / 160);
                if (shown >= 0 && shown != k) mixed = 1;
                shown = k; if (first < 0) first = y;
                break;
            }
        }
    }
    SM_SHOWN_BUFFER = shown; SM_MIXED_BUFFERS = mixed;
    SmUpdate *cur = shown >= 0 ? &upd[shown] : NULL, *prev = shown >= 0 ? &upd[shown + 1] : NULL;
    int ok = cur && !mixed && cur->valid && cur->nrows;
    static uint8_t *full; int hd = SM_HD && S == 4;
    if (hd) { if (!full) full = malloc(1280 * 1024 * 3); scale4x_rgb(rgb1x, full); }
    if (!ok && hd) { memcpy(out, full, 1280 * 1024 * 3); return 0; }
    if (!ok) {              /* not a normal playfield frame (or the original tore): show the frame as it is */
        for (int y = 0; y < 256 * S; y++) {
            const uint8_t *src = rgb1x + (size_t)(y / S) * 320 * 3; uint8_t *o = out + (size_t)y * W * 3;
            for (int x = 0; x < 320; x++) for (int j = 0; j < S; j++) memcpy(o + 3 * (x * S + j), src + 3 * x, 3);
        }
        return 0;
    }
    int nrows = cur->nrows;
    cur->woff = wrapmod(rowof[first] - first, nrows);           /* window position for this update */
    woff_tab[cur->frame & 63].frame = cur->frame; woff_tab[cur->frame & 63].woff = cur->woff;
    if (prev->woff < 0 && woff_tab[prev->frame & 63].frame == prev->frame) prev->woff = woff_tab[prev->frame & 63].woff;
    /* 2. how far between prev and cur are we? */
    double phase = 1.0; int interp = 0, wd = 0;
    int interval = cur->frame - prev->frame;
    if (now >= 0 && prev->valid && prev->nrows == nrows && interval > 0 && interval <= 4) {
        phase = (now - (cur->frame + 1)) / interval;
        if (phase < 0) phase = 0; if (phase > 1) phase = 1;
        interp = 1;
        if (prev->woff >= 0) {
            wd = wrapmod(cur->woff - prev->woff + nrows / 2, nrows) - nrows / 2;
            if (wd > 24 || wd < -24) wd = 0;                         /* a jump, not a scroll */
        }
    }
    size_t need = (size_t)nrows * S * W;
    if (need > idxcap) { free(idx); idx = malloc(need); idxcap = need; }
    compose_update(cur, interp ? prev : NULL, interp ? phase : 1.0, S, idx);
    /* 3. screen lines: playfield lines through the (sliding) window, others from the normal frame */
    int wshift = (int)((1.0 - phase) * wd * S + (wd >= 0 ? 0.5 : -0.5));     /* in sub-lines */
    int used = 0, HS = nrows * S;
    for (int y = 0; y < 256; y++) {
        int r = rowof[y];
        for (int k = 0; k < S; k++) {
            uint8_t *o = out + ((size_t)(y * S + k) * W) * 3;
            if (r >= 0) {
                int R = wrapmod(r * S + k - wshift, HS);
                const uint8_t *src = idx + (size_t)R * W;
                const uint8_t (*pal)[3] = (const uint8_t (*)[3])DISP_LINE_PAL[y];
                for (int x = 0; x < W; x++) { const uint8_t *c = pal[src[x] & 31]; o[3 * x] = c[0]; o[3 * x + 1] = c[1]; o[3 * x + 2] = c[2]; }
            } else if (hd) {
                memcpy(o, full + ((size_t)(y * S + k) * W) * 3, (size_t)W * 3);
            } else {
                const uint8_t *src = rgb1x + (size_t)y * 320 * 3;
                for (int x = 0; x < 320; x++) for (int j = 0; j < S; j++) memcpy(o + 3 * (x * S + j), src + 3 * x, 3);
            }
        }
        if (r >= 0) used++;
    }
    return used;          /* number of screen lines drawn by the interpolator */
}

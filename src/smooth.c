/* Motion interpolation: capture the game's per-update draw calls and recompose the playfield in between
   updates (see smooth.h). */
#include "smooth.h"
#include "m68k_rt.h"
#include "amiga.h"
#include "hdpack.h"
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

/* ---- HD art replacement: identify graphics by their pixels ---- */
/* The source picture of an object: per pixel its colour index (low 4 bits), 0x10 = part of the shape.
   Blitter objects are read unshifted from their source (mask + 4 bitplanes); CPU-drawn ones from their writes. */
static void sprite_source(const SmSprite *s, uint8_t *img) {
    memset(img, 0, (size_t)s->gw * (size_t)s->gh);
    if (s->residual) {
        for (int k = 0; k < s->nwr; k++) {
            const SmWrite *w = &s->wr[k];
            int x = w->x - s->gx, y = w->row - s->gy;
            if (x < 0 || y < 0 || x >= s->gw || y >= s->gh) continue;
            uint8_t *c = img + (size_t)y * s->gw + x;
            *c = (uint8_t)(0x10 | (*c & ~(1u << w->plane)) | (w->bit << w->plane));
        }
        return;
    }
    int ww = s->gw / 16;
    for (int y = 0; y < s->gh; y++)
        for (int x = 0; x < ww; x++) {
            uint32_t a = rdw(s->ga + (uint32_t)(y * (2 * ww + s->gamod) + 2 * x));
            if (x == 0) a &= s->gafwm;
            if (x == ww - 1) a &= s->galwm;
            uint32_t pl[4];
            for (int p = 0; p < 4; p++) pl[p] = rdw(s->gb[p] + (uint32_t)(y * (2 * ww + s->gbmod) + 2 * x));
            for (int i = 0; i < 16; i++) {
                if (!((a >> (15 - i)) & 1)) continue;
                int v = 0; for (int p = 0; p < 4; p++) v |= (int)((pl[p] >> (15 - i)) & 1) << p;
                img[(size_t)y * s->gw + x * 16 + i] = (uint8_t)(0x10 | v);
            }
        }
}
static void sprite_key(SmSprite *s) {
    if (s->gw <= 0 || s->gh <= 0 || s->gw > 512 || s->gh > 256) { s->gkey = 0; return; }
    static uint8_t img[512 * 256];
    sprite_source(s, img);
    s->gkey = hd_hash(img, (size_t)s->gw * (size_t)s->gh, (uint64_t)s->gw << 16 | (uint64_t)s->gh | (uint64_t)s->residual << 40);
    if (!s->gkey) s->gkey = 1;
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
        s.gx = s.x; s.gy = s.y; s.gw = s.w; s.gh = s.h; sprite_key(&s);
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
        if (s.nwr) {
            s.x = bx0; s.y = by0; s.w = bx1 - bx0 + 1; s.h = by1 - by0 + 1;
            int same = 1; for (int p = 1; p < n; p++) same &= cur[i + p].bmod == b->bmod && cur[i + p].con1 == b->con1;
            if (n == 4 && same && (b->con1 >> 12) == (b->con0 >> 12)) {   /* a full 4-plane object: its graphic can be replaced */
                s.gx = ux0 + (b->con0 >> 12); s.gy = uy0; s.gw = b->w * 16; s.gh = b->h;
                s.ga = b->a & 0x7fffe; s.gamod = b->amod; s.gbmod = b->bmod; s.gafwm = (uint16_t)b->afwm; s.galwm = (uint16_t)b->alwm;
                for (int p = 0; p < 4; p++) s.gb[p] = cur[i + p].b & 0x7fffe;
                sprite_key(&s);
            }
            u.spr[u.nspr++] = s;
        }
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

/* ---- HD art replacement (hdpack.h) while composing at 4x ----
   Nothing here feeds back into the game: it only decides which colour each output pixel gets. */
#define HD_STORE_BASE 0x5ff40u       /* the game's background store: a ring of 256 lines, 8x8 tiles from its start */
static uint8_t hd_pal[16][3];        /* playfield colours of the picture being drawn */
static int hd_active;                /* set by smooth_render_hires around its compose (4x only) */
static uint8_t *hd_own; static size_t hd_owncap;   /* per 4x pixel: 0 background, 255 original object pixels, k: HD layer k */
typedef struct { const HdImg *im; int ox, oy, w4, h4; } HdLayer;
static HdLayer hd_lay[254]; static int hd_nlay;
typedef struct { int t0; const HdImg *im[40]; } HdTileRow;
static HdTileRow hd_trow[96]; static int hd_ntrow;
static int32_t *hd_ymap; static size_t hd_ymapcap;  /* per 4x row: tile row << 8 | line in tile at 4x (0..31); -1 none */
int SM_PACK_FRAME;
long SM_AUTO_BUDGET = 1500000;   /* automatic-art work per picture (about 1-2 ms) */

/* Palettes and fades. The game fades by scaling every colour towards black (16 steps). A faded picture shows the
   same graphics, so their identity uses the full-brightness palette and the art is darkened by the same amount.
   Known full palettes come from the pack (palettes.txt) and from palettes that stay unchanged for a while. */
static uint8_t hd_pals[128][16][3]; static int hd_npals, hd_pals_loaded;
static int hd_fade = 15;             /* 15 = full brightness, 0 = black */
static uint8_t hd_curpal[16][3];     /* the colours actually shown (differs from hd_pal while fading) */
static int hd_dump_ok;               /* the palette is a known full one: originals may be dumped */
static void hd_pal_add(const uint8_t p[16][3], int save) {
    for (int i = 0; i < hd_npals; i++) if (!memcmp(hd_pals[i], p, 48)) return;
    if (hd_npals >= 128) return;
    memcpy(hd_pals[hd_npals++], p, 48);
    if (save && hd_dumping()) hd_dump_palette(p);
    if (save) hd_learned_palette(p);         /* remembered for next time, so fades are recognised at once */
}
static int fade_of(const uint8_t ref[16][3], const uint8_t cur[16][3]) {   /* k (0..15) if cur = ref at k/15, else -1 */
    int best = -1, beste = 1 << 30;
    for (int k = 15; k >= 0; k--) {
        int okk = 1, err = 0;
        for (int c = 0; c < 16 && okk; c++) for (int j = 0; j < 3; j++) {
            int r = ref[c][j] >> 4, v = cur[c][j] >> 4, e = v * 15 - r * k;
            if (e < -15 || e > 15) { okk = 0; break; }      /* within one step */
            err += e < 0 ? -e : e;
        }
        if (okk && err < beste) { beste = err; best = k; }
    }
    return best;
}
static void hd_resolve_palette(const uint8_t cur[16][3]) {
    static uint8_t last[16][3]; static int same;
    if (!hd_pals_loaded) {
        hd_pals_loaded = 1; uint8_t (*pp)[16][3]; int n = hd_pack_palettes(&pp);
        for (int i = 0; i < n; i++) hd_pal_add(pp[i], 0);
    }
    same = memcmp(last, cur, 48) ? 0 : same + 1; memcpy(last, cur, 48); memcpy(hd_curpal, cur, 48);
    int best = -1, bk = 0, bb = -1;
    for (int i = 0; i < hd_npals; i++) {
        int k = fade_of(hd_pals[i], cur); if (k < 0) continue;
        int br = 0; for (int c = 0; c < 16; c++) br += hd_pals[i][c][0] + hd_pals[i][c][1] + hd_pals[i][c][2];
        if (br > bb) { bb = br; best = i; bk = k; }          /* the brightest palette this can be a fade of */
    }
    if (best >= 0 && (bk > 0 || same < 25)) { memcpy(hd_pal, hd_pals[best], 48); hd_fade = bk; hd_dump_ok = bk == 15; return; }
    memcpy(hd_pal, cur, 48); hd_fade = 15; hd_dump_ok = 0;
    if (same >= 25) { hd_pal_add(cur, 1); hd_dump_ok = 1; }   /* steady for half a second: a full palette */
}

static void hd_to_rgba(const uint8_t *img, int w, int h, uint8_t *rgba) {      /* index | 0x10 shape -> RGBA */
    for (int i = 0; i < w * h; i++) {
        memcpy(rgba + 4 * i, hd_pal[img[i] & 15], 3); rgba[4 * i + 3] = (img[i] & 0x10) ? 255 : 0;
    }
}
static uint32_t bg_src(const SmUpdate *n, const SmUpdate *p, int dy, int q) {   /* store address of background row q */
    if (!p) p = n;
    if (q >= 0 && q < n->nrows) return n->src[q];
    int qp = q + dy;
    if (qp >= 0 && qp < p->nrows) return p->src[qp];
    return 0;
}
static const uint8_t *bg_row(const SmUpdate *n, const SmUpdate *p, int dy, int q);
static void decode_bytes(const uint8_t *b, uint8_t *out);
/* the tile row containing background row q: index into hd_trow (or -1), and q's line within the tile */
static int hd_tile_row(const SmUpdate *n, const SmUpdate *p, int dy, int q, int *line) {
    uint32_t a = bg_src(n, p, dy, q);
    if (a < HD_STORE_BASE || (a - HD_STORE_BASE) % 160) return -1;
    int ph = (int)((a - HD_STORE_BASE) / 160) & 7, t0 = q - ph;
    *line = ph;
    for (int i = hd_ntrow - 1; i >= 0; i--) if (hd_trow[i].t0 == t0) return i;
    uint32_t a0 = a - 160u * (uint32_t)ph;
    for (int k = 0; k < 8; k++) if (bg_src(n, p, dy, t0 + k) != a0 + 160u * (uint32_t)k) return -1;
    if (hd_ntrow >= 96) return -1;
    HdTileRow *tr = &hd_trow[hd_ntrow]; tr->t0 = t0;
    const uint8_t *rows[8]; for (int k = 0; k < 8; k++) rows[k] = bg_row(n, p, dy, t0 + k);
    for (int c = 0; c < 40; c++) {
        uint8_t d[32];
        for (int k = 0; k < 8; k++) for (int pl = 0; pl < 4; pl++) d[k * 4 + pl] = rows[k][pl * 40 + c];
        uint64_t key = hd_mix(hd_hash(d, 32, 't'), hd_pal);
        tr->im[c] = HD_PACK ? hd_find('t', key) : NULL;
        if (!tr->im[c] && HD_AUTO) {               /* no art in the pack: the automatic 4x picture */
            int known; tr->im[c] = hd_auto_find('t', key, &known);
            if (!known && HD_AUTO_BUDGET > 0) {
                uint8_t cimg[16 * 16], crgba[16 * 16 * 4];
                for (int y = 0; y < 16; y++) {
                    uint8_t ln[320]; decode_bytes(bg_row(n, p, dy, t0 - 4 + y), ln);
                    for (int x = 0; x < 16; x++) { int xx = c * 8 - 4 + x; xx = xx < 0 ? 0 : xx > 319 ? 319 : xx; cimg[y * 16 + x] = (uint8_t)(0x10 | ln[xx]); }
                }
                hd_to_rgba(cimg, 16, 16, crgba); tr->im[c] = hd_auto_make('t', key, crgba, 16, 16, 4);
            }
        }
        if (hd_dumping() && hd_dump_ok && !hd_dump_known('t', key)) {
            uint8_t img[64], rgba[256];
            for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
                int v = 0; for (int pl = 0; pl < 4; pl++) v |= ((d[y * 4 + pl] >> (7 - x)) & 1) << pl;
                img[y * 8 + x] = (uint8_t)(0x10 | v);
            }
            hd_to_rgba(img, 8, 8, rgba); hd_dump('t', key, 8, 8, rgba, SM_PACK_FRAME);
            /* the tile with 4 pixels of its surroundings here, so an upscaler can join tiles without seams */
            uint8_t cimg[16 * 16], crgba[16 * 16 * 4];
            for (int y = 0; y < 16; y++) {
                uint8_t ln[320]; decode_bytes(bg_row(n, p, dy, t0 - 4 + y), ln);
                for (int x = 0; x < 16; x++) { int xx = c * 8 - 4 + x; xx = xx < 0 ? 0 : xx > 319 ? 319 : xx; cimg[y * 16 + x] = (uint8_t)(0x10 | ln[xx]); }
            }
            hd_to_rgba(cimg, 16, 16, crgba); hd_dump_context('t', key, 16, 16, crgba);
        }
    }
    return hd_ntrow++;
}
static inline void hd_blend(uint8_t *c, const uint8_t *t, int fade) {   /* texel t (RGBA, darkened to fade/15) over c */
    if (!t[3]) return;
    const uint8_t *src = t;
    if (fade != 15)                         /* a colour of the full palette fades exactly as the game fades it */
        for (int c = 0; c < 16; c++) if (hd_pal[c][0] == t[0] && hd_pal[c][1] == t[1] && hd_pal[c][2] == t[2]) { src = hd_curpal[c]; fade = 15; break; }
    for (int k = 0; k < 3; k++) {
        int v = fade == 15 ? src[k] : (t[k] * fade + 7) / 15;
        c[k] = t[3] == 255 ? (uint8_t)v : (uint8_t)((v * t[3] + c[k] * (255 - t[3]) + 127) / 255);
    }
}
static inline const uint8_t *hd_texel(const HdImg *im, int x, int y, int w, int h) {   /* (x, y) of a w x h area */
    if (im->w == w && im->h == h) return im->rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;   /* art at exactly 4x */
    return im->rgba + ((size_t)(y * im->h / h) * (size_t)im->w + (size_t)(x * im->w / w)) * 4;
}

static int compose_update(const SmUpdate *n, const SmUpdate *p, double phase, int S, uint8_t *out) {
    int hd = SM_HD && S == 4;
    int pk = hd_active && S == 4;                  /* HD art replacement for this picture */
    int ok = p && n->valid && p->valid && n->nrows == p->nrows;
    if (!n->nrows) return 0;
    if (!ok) phase = 1.0;
    if (phase < 0) phase = 0; if (phase > 1) phase = 1;
    int W = 320 * S, H = n->nrows * S;
    int dy = ok ? scroll_delta(n, p) : 0;
    if (!p) p = n;
    if (pk) {
        size_t need = (size_t)W * (size_t)H;
        if (need > hd_owncap) { free(hd_own); hd_own = malloc(need); hd_owncap = need; }
        if ((size_t)H > hd_ymapcap) { free(hd_ymap); hd_ymap = malloc(sizeof(int32_t) * (size_t)H); hd_ymapcap = (size_t)H; }
        memset(hd_own, 0, need); hd_nlay = 0; hd_ntrow = 0;
    }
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
            if (pk) {
                int q = sub / 4 - M, k = sub % 4, l, t = hd_tile_row(n, p, dy, q, &l);
                hd_ymap[Y] = t < 0 ? -1 : t << 8 | (l * 4 + k);
            }
        }
    }
    else for (int Y = 0; Y < H; Y++) {
        double fq = (double)Y / S - shift;
        int q = (int)(fq >= 0 ? fq : fq - 1);         /* floor */
        const uint8_t *addr = bg_row(n, p, dy, q);
        if (addr != cached) { decode_bytes(addr, line); cached = addr; }
        uint8_t *o = out + (size_t)Y * W;
        for (int x = 0; x < 320; x++) { uint8_t v = line[x]; for (int k = 0; k < S; k++) o[x * S + k] = v; }
        if (pk) {
            double f4 = (double)Y - shift * S; int i4 = (int)(f4 >= 0 ? f4 + 1e-6 : f4 - 1 + 1e-6);
            int qq = i4 >= 0 ? i4 / 4 : -((-i4 + 3) / 4), k = i4 - qq * 4, l, t = hd_tile_row(n, p, dy, qq, &l);
            hd_ymap[Y] = t < 0 ? -1 : t << 8 | (l * 4 + k);
        }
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
        if (pk && s->gkey) {                       /* replacement art for this object? */
            char kind = s->residual ? 'o' : 's';
            uint64_t key = hd_mix(s->gkey, hd_pal);
            if (hd_dumping() && hd_dump_ok && !hd_dump_known(kind, key)) {
                static uint8_t img[512 * 256], rgba[512 * 256 * 4];
                sprite_source(s, img); hd_to_rgba(img, s->gw, s->gh, rgba);
                hd_dump(kind, key, s->gw, s->gh, rgba, SM_PACK_FRAME);
            }
            const HdImg *im = HD_PACK ? hd_find(kind, key) : NULL;
            if (!im && HD_AUTO) {
                int known; im = hd_auto_find(kind, key, &known);
                if (!known && HD_AUTO_BUDGET > 0) {         /* the object with 2 transparent pixels around it */
                    static uint8_t img[512 * 256], cimg[516 * 260], crgba[516 * 260 * 4];
                    int cw = s->gw + 4, ch = s->gh + 4;
                    sprite_source(s, img); memset(cimg, 0, (size_t)cw * ch);
                    for (int y = 0; y < s->gh; y++) memcpy(cimg + (size_t)(y + 2) * cw + 2, img + (size_t)y * s->gw, (size_t)s->gw);
                    hd_to_rgba(cimg, cw, ch, crgba); im = hd_auto_make(kind, key, crgba, cw, ch, 2);
                }
            }
            if (im && hd_nlay < 254) {
                HdLayer *L = &hd_lay[hd_nlay++];
                L->im = im; L->ox = s->gx * S + DX; L->oy = s->gy * S + DY; L->w4 = s->gw * S; L->h4 = s->gh * S;
                for (int yy = 0; yy < L->h4; yy++) {
                    int Y = L->oy + yy; if (Y < 0 || Y >= H) continue;
                    uint8_t *ow = hd_own + (size_t)Y * W;
                    for (int xx = 0; xx < L->w4; xx++) {
                        int X = L->ox + xx; if (X < 0 || X >= W) continue;
                        if (hd_texel(im, xx, yy, L->w4, L->h4)[3]) ow[X] = (uint8_t)hd_nlay;
                    }
                }
                continue;                          /* drawn from the art only: the original pixels stay underneath */
            }
        }
        if (hd && s->w > 0 && s->h > 0 && s->w <= 400 && s->h <= 300) {
            /* the object as a small picture: per pixel which planes it writes (mask) and their values,
               upscaled, then laid over the background. Writes outside its box (edge wrap) stay as they are. */
            int pw = s->w + 2, ph = s->h + 2;
            static uint8_t *pkb, *pk4; static size_t pcap;
            if ((size_t)pw * ph > pcap) { free(pkb); free(pk4); pcap = (size_t)pw * ph; pkb = malloc(pcap); pk4 = malloc(pcap * 16); }
            memset(pkb, 0, (size_t)pw * ph);
            for (int k = 0; k < s->nwr; k++) {
                const SmWrite *w = &s->wr[k];
                int px = w->x - s->x + 1, py = w->row - s->y + 1;
                uint8_t m = (uint8_t)(1u << w->plane), v = w->bit ? m : 0;
                if (px >= 1 && px <= s->w && py >= 1 && py <= s->h) {
                    uint8_t *c = pkb + (size_t)py * pw + px;
                    *c = (uint8_t)((*c | (m << 4)) & ~m) | v;          /* high nibble: planes written, low: values */
                } else {
                    for (int yy = 0; yy < S; yy++) {
                        int Y = w->row * S + yy + DY; if (Y < 0 || Y >= H) continue;
                        uint8_t *o = out + (size_t)Y * W;
                        for (int xx = 0; xx < S; xx++) {
                            int X = w->x * S + xx + DX; if (X < 0 || X >= W) continue;
                            o[X] = (uint8_t)((o[X] & ~m) | v);
                            if (pk) hd_own[(size_t)Y * W + X] = 255;
                        }
                    }
                }
            }
            scale4x8(pkb, pw, ph, pk4);
            int ox = (s->x - 1) * 4 + DX, oy = (s->y - 1) * 4 + DY;
            for (int yy = 0; yy < ph * 4; yy++) {
                int Y = oy + yy; if (Y < 0 || Y >= H) continue;
                const uint8_t *src = pk4 + (size_t)yy * pw * 4; uint8_t *o = out + (size_t)Y * W;
                for (int xx = 0; xx < pw * 4; xx++) {
                    uint8_t c = src[xx]; if (!c) continue;
                    int X = ox + xx; if (X < 0 || X >= W) continue;
                    uint8_t m = c >> 4; o[X] = (uint8_t)((o[X] & ~m) | (c & 15));
                    if (pk) hd_own[(size_t)Y * W + X] = 255;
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
                    if (pk) hd_own[(size_t)Y * W + X] = 255;
                }
            }
        }
    }
    return ok;
}

/* colour of composed pixel X of 4x row R: HD art where there is some, else the original colour */
static inline void hd_pixel(int R, int X, uint8_t o, const HdTileRow *tr, int ty, const uint8_t *orig, uint8_t *c) {
    c[0] = orig[0]; c[1] = orig[1]; c[2] = orig[2];
    if (o == 255) return;
    if (tr) { const HdImg *im = tr->im[X >> 5]; if (im) hd_blend(c, hd_texel(im, X & 31, ty, 32, 32), hd_fade); }
    if (o) { const HdLayer *L = &hd_lay[o - 1]; hd_blend(c, hd_texel(L->im, X - L->ox, R - L->oy, L->w4, L->h4), hd_fade); }
}

/* counts sightings of a cell; 1 once it has been seen in 8 different game frames */
typedef struct { uint64_t k; int n, last; } HdCount;
static int hd_seen_often(uint64_t key) {
    static HdCount *t; static size_t cap, n;
    if ((n + 1) * 2 > cap) {
        HdCount *old = t; size_t oc = cap; cap = cap ? cap * 2 : 8192; t = calloc(cap, sizeof *t); n = 0;
        for (size_t i = 0; i < oc; i++) {
            if (!old[i].k) continue;
            size_t j = (size_t)(old[i].k >> 7) & (cap - 1); while (t[j].k) j = (j + 1) & (cap - 1);
            t[j] = old[i]; n++;
        }
        free(old);
    }
    size_t j = (size_t)(key >> 7) & (cap - 1);
    while (t[j].k && t[j].k != key) j = (j + 1) & (cap - 1);
    if (!t[j].k) { t[j].k = key; n++; t[j].last = -1; }
    if (t[j].last != SM_PACK_FRAME) { t[j].last = SM_PACK_FRAME; t[j].n++; }   /* counted once per game frame */
    return t[j].n >= 8;
}

/* screen cells outside the playfield (score bar, title and other screens): 8x8 cells of the 1x picture,
   identified by their RGB pixels. lines[y] = 1 where screen line y may be replaced. */
static void hd_cells(const uint8_t *rgb1x, const uint8_t *lines, uint8_t *out) {
    for (int cy = 0; cy < 32; cy++) {
        int okl = 1; for (int k = 0; k < 8; k++) okl &= lines[cy * 8 + k];
        if (!okl) continue;
        for (int cx = 0; cx < 40; cx++) {
            uint8_t d[192]; int uni = 1;
            for (int y = 0; y < 8; y++) memcpy(d + y * 24, rgb1x + ((size_t)(cy * 8 + y) * 320 + cx * 8) * 3, 24);
            for (int i = 3; i < 192 && uni; i++) uni = d[i] == d[i % 3];
            if (uni) continue;                         /* plain colour: nothing to replace */
            uint64_t key = hd_hash(d, 192, 'c'); if (!key) key = 1;
            if (hd_dumping() && hd_seen_often(key) && !hd_dump_known('c', key)) {   /* cells of moving pictures change every frame: skip those */
                uint8_t rgba[256]; for (int i = 0; i < 64; i++) { memcpy(rgba + 4 * i, d + 3 * i, 3); rgba[4 * i + 3] = 255; }
                hd_dump('c', key, 8, 8, rgba, SM_PACK_FRAME);
            }
            const HdImg *im = HD_PACK ? hd_find('c', key) : NULL;
            if (!im && HD_AUTO) {
                int known; im = hd_auto_find('c', key, &known);
                if (!known && HD_AUTO_BUDGET > 0 && hd_seen_often(key)) {   /* not for one-off cells of moving pictures */         /* the cell with 4 pixels of its surroundings */
                    uint8_t crgba[16 * 16 * 4];
                    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
                        int yy = cy * 8 - 4 + y, xx = cx * 8 - 4 + x;
                        yy = yy < 0 ? 0 : yy > 255 ? 255 : yy; xx = xx < 0 ? 0 : xx > 319 ? 319 : xx;
                        memcpy(crgba + (y * 16 + x) * 4, rgb1x + ((size_t)yy * 320 + xx) * 3, 3); crgba[(y * 16 + x) * 4 + 3] = 255;
                    }
                    im = hd_auto_make('c', key, crgba, 16, 16, 4);
                }
            }
            if (!im) continue;
            for (int y = 0; y < 32; y++) {
                uint8_t *o = out + ((size_t)(cy * 32 + y) * 1280 + cx * 32) * 3;
                for (int x = 0; x < 32; x++) hd_blend(o + 3 * x, hd_texel(im, x, y, 32, 32), 15);
            }
        }
    }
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
    int pack = S == 4 && (HD_PACK || HD_AUTO || hd_dumping());   /* HD art replacement / dumping originals */
    HD_AUTO_BUDGET = SM_AUTO_BUDGET;                         /* automatic art: a little more each picture */
    uint8_t cell_lines[256];
    static uint32_t pf_lo[4], pf_hi[4]; static int npf;   /* playfield buffers seen in full updates */
    for (int k = 0; k < 2; k++) {
        const SmUpdate *u = &upd[k]; if (!u->valid) continue;
        uint32_t lo = u->dst[0], hi = u->dst[0] + 160u * (uint32_t)u->nrows; int known = 0;
        for (int i = 0; i < npf; i++) if (pf_lo[i] == lo) { known = 1; if (hi > pf_hi[i]) pf_hi[i] = hi; }
        if (!known) { int i = npf < 4 ? npf++ : 3; pf_lo[i] = lo; pf_hi[i] = hi; }
    }
    for (int y = 0; y < 256; y++) {          /* screen cells: lines that do not show a playfield buffer */
        uint32_t ptr = DISP_LINE_PTR[y]; int pf = 0;
        for (int i = 0; i < npf && !pf; i++) pf = ptr >= pf_lo[i] && ptr < pf_hi[i];
        cell_lines[y] = !pf;
    }
    if (hd) { if (!full) full = malloc(1280 * 1024 * 3); scale4x_rgb(rgb1x, full); }
    if (!ok && hd) { memcpy(out, full, 1280 * 1024 * 3); if (pack) hd_cells(rgb1x, cell_lines, out); return 0; }
    if (!ok) {              /* not a normal playfield frame (or the original tore): show the frame as it is */
        for (int y = 0; y < 256 * S; y++) {
            const uint8_t *src = rgb1x + (size_t)(y / S) * 320 * 3; uint8_t *o = out + (size_t)y * W * 3;
            for (int x = 0; x < 320; x++) for (int j = 0; j < S; j++) memcpy(o + 3 * (x * S + j), src + 3 * x, 3);
        }
        if (pack) hd_cells(rgb1x, cell_lines, out);
        return 0;
    }
    if (pack) {             /* the playfield's colours (the same on all its lines): part of every graphic's identity */
        int mid = -1, cnt = 0;
        for (int y = 0; y < 256; y++) if (rowof[y] >= 0 && cnt++ == 80) mid = y;
        if (mid < 0) for (int y = 255; y >= 0; y--) if (rowof[y] >= 0) { mid = y; break; }
        uint8_t cur[16][3]; for (int c = 0; c < 16; c++) memcpy(cur[c], DISP_LINE_PAL[mid][c], 3);
        hd_resolve_palette(cur);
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
    hd_active = pack;
    compose_update(cur, interp ? prev : NULL, interp ? phase : 1.0, S, idx);
    hd_active = 0;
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
                if (pack) {
                    const uint8_t *ow = hd_own + (size_t)R * W; int32_t ym = hd_ymap[R];
                    const HdTileRow *tr = ym >= 0 ? &hd_trow[ym >> 8] : NULL; int ty = ym & 255;
                    for (int x = 0; x < W; x++) {
                        const uint8_t *c = pal[src[x] & 31]; uint8_t w8 = ow[x];
                        const HdImg *ti = tr ? tr->im[x >> 5] : NULL;
                        if (!w8 && ti && ti->w == 32 && ti->h == 32 && hd_fade == 15) {   /* common case: a 4x tile texel */
                            const uint8_t *t = ti->rgba + ((size_t)ty * 32 + (size_t)(x & 31)) * 4;
                            if (t[3] == 255) { o[3 * x] = t[0]; o[3 * x + 1] = t[1]; o[3 * x + 2] = t[2]; continue; }
                        }
                        if (w8 == 255 || (!w8 && !ti)) { o[3 * x] = c[0]; o[3 * x + 1] = c[1]; o[3 * x + 2] = c[2]; }
                        else hd_pixel(R, x, w8, tr, ty, c, o + 3 * x);
                    }
                } else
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
    if (pack) hd_cells(rgb1x, cell_lines, out);
    return used;          /* number of screen lines drawn by the interpolator */
}

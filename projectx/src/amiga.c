/* Minimal Amiga machine for the native Rainbow Islands build.
   Line-by-line port of tools/amiga.py, tools/blitter.py and tools/display.py (same timing model and quirks),
   so native runs can be validated byte-for-byte against the Python reference emulator. */
#include "m68k_rt.h"
#include "amiga.h"
#include "smooth.h"
#include "whdload.h"
#include <string.h>
#include <math.h>

uint32_t D[8], A[8], PC, USP, SSP;
int XF, NF, ZF, VF, CF, SF, TF, IPL, STOPPED;
uint64_t CYCLES, ICOUNT;
uint32_t PCS;
uint8_t MEM[CHIP];
int BATCH;
int RT_BATCH = 200;
uint8_t *EXECUTED;
uint32_t IMG_BASE = 0x1000, IMG_END;
int OPT_ISLAND = -1, OPT_LIVES = 0;

#define FRAME 141800
#define SCAN (FRAME / 313)

typedef struct { int pra, prb, ddra, ddrb; int64_t ta, tb, la, lb; int cra, crb, icr, mask, sdr; uint32_t tod; } CIA;
static CIA ciaa, ciab;
static uint16_t custom[0x100];
static int intena = 0x4000, intreq = 0, dmacon = 0x0200, adkcon = 0;
static uint64_t last_e = 0, next_vb = FRAME, frame_start = 0;

AmigaState AM;                 /* public: frame, input, options */



/* ---------------- copper event queue ---------------- */
/* copper: executed live, one instruction at a time, reading the list from memory as it goes */
static uint32_t cop_pc; static int cop_line, cop_wait = -1, cop_halt = 1, cop_count;
static int64_t cop_now = -1;      /* while applying a copper write: its own time (cycles into the frame), else -1 */
static uint32_t first_bp[4];      /* analysis: first BPLxPT value written by the copper this frame */

/* ---------------- display write log ---------------- */
typedef struct { int line; uint16_t reg, val; } DispW;
static DispW dw[8192]; static int dw_n = 0;
static uint16_t dregs[0x200]; static int ddmacon = 0;
static int lof = 1;                      /* interlace: long/short frame toggle */

static int is_display_reg(int r) {
    return r == 0x08e || r == 0x090 || r == 0x092 || r == 0x094 || r == 0x096 || r == 0x100 || r == 0x102 ||
           r == 0x104 || r == 0x108 || r == 0x10a || (r >= 0x0e0 && r < 0x0f8) || (r >= 0x120 && r < 0x1c0);
}

void rt_fatal(const char *msg, uint32_t a) {
    fprintf(stderr, "FATAL: %s at $%x (pc $%x, frame %d)\n", msg, a, PCS, AM.frame);
    exit(3);
}
void rt_unknown_pc(uint32_t pc) {
    fprintf(stderr, "FATAL: jump to untranslated address $%x (from $%x, frame %d)\n"
                    "       run the tracer over this part of the game and rebuild to include it.\n", pc, PCS, AM.frame);
    exit(4);
}

/* ---------------- CIA ---------------- */
static int64_t pymod(int64_t a, int64_t m) { int64_t r = a % m; return r < 0 ? r + m : r; }
static int cia_tick(CIA *c, int64_t e) {
    int fired = 0;
    for (int t = 0; t < 2; t++) {
        int cr = t ? c->crb : c->cra;
        if (!(cr & 1)) continue;
        int64_t *tv = t ? &c->tb : &c->ta, latch = t ? c->lb : c->la;
        int64_t v = *tv - e;
        if (v < 0) {
            c->icr |= t ? 2 : 1; fired = 1;
            if (cr & 8) { if (t) c->crb &= ~1; else c->cra &= ~1; v = latch; }
            else v = pymod(v, latch + 1);              /* continuous mode: reload from the latch and keep counting */
        }
        *tv = v;
    }
    return fired && (c->icr & c->mask);
}
static uint32_t cia_read(CIA *c, int r) {
    switch (r) {
    case 0: return c->pra; case 1: return c->prb; case 2: return c->ddra; case 3: return c->ddrb;
    case 4: return (uint32_t)(c->ta & 0xff); case 5: return (uint32_t)(c->ta >> 8);
    case 6: return (uint32_t)(c->tb & 0xff); case 7: return (uint32_t)(c->tb >> 8);
    case 8: case 9: case 10: return (c->tod >> (8 * (r - 8))) & 0xff;
    case 12: return c->sdr;
    case 13: { uint32_t v = c->icr | ((c->icr & c->mask) ? 0x80 : 0); c->icr = 0; return v; }
    case 14: return c->cra; case 15: return c->crb;
    }
    return 0;
}
static void cia_write(CIA *c, int r, int v) {
    switch (r) {
    case 0: c->pra = (c->pra & ~c->ddra) | (v & c->ddra); break;
    case 1: c->prb = v; break;
    case 2: c->ddra = v; break;
    case 3: c->ddrb = v; break;
    case 4: c->la = (c->la & 0xff00) | v; break;
    case 5: c->la = (c->la & 0xff) | (v << 8);
        if (!(c->cra & 1)) c->ta = c->la;
        if (c->cra & 8) { c->cra |= 1; c->ta = c->la; }
        break;
    case 6: c->lb = (c->lb & 0xff00) | v; break;
    case 7: c->lb = (c->lb & 0xff) | (v << 8);
        if (!(c->crb & 1)) c->tb = c->lb;
        if (c->crb & 8) { c->crb |= 1; c->tb = c->lb; }
        break;
    case 12: c->sdr = v; break;
    case 13: if (v & 0x80) c->mask |= v & 0x7f; else c->mask &= ~v & 0x7f; break;
    case 14: if (v & 0x10) c->ta = c->la; c->cra = v & 0xef; break;
    case 15: if (v & 0x10) c->tb = c->lb; c->crb = v & 0xef; break;
    }
}
static uint32_t cia_rw(uint32_t a, int v, int is_write) {
    CIA *c; int r = (a >> 8) & 15;
    if (a & 1) { c = &ciaa; if (a < 0xbfe001 || a >= 0xbff000) return 0; }
    else c = &ciab;
    if (!is_write) {
        if (c == &ciaa && r == 0) return (c->pra & 0x3f) | (AM.fire ? 0 : 0x80) | 0x40;
        return cia_read(c, r);
    }
    cia_write(c, r, v);
    return 0;
}

/* ---------------- blitter (port of blitter.py) ---------------- */
static uint32_t minterm(int lf, uint32_t a, uint32_t b, uint32_t c) {
    uint32_t na = ~a & 0xffff, nb = ~b & 0xffff, nc = ~c & 0xffff, r = 0;
    if (lf & 0x80) r |= a & b & c;
    if (lf & 0x40) r |= a & b & nc;
    if (lf & 0x20) r |= a & nb & c;
    if (lf & 0x10) r |= a & nb & nc;
    if (lf & 0x08) r |= na & b & c;
    if (lf & 0x04) r |= na & b & nc;
    if (lf & 0x02) r |= na & nb & c;
    if (lf & 0x01) r |= na & nb & nc;
    return r;
}
static void blit(void) {
    #define R(off) custom[(off) >> 1]
    int con0 = R(0x40), con1 = R(0x42);
    if (con1 & 1) { AM.line_blits++; return; }
    int size = R(0x58), h = (size >> 6) ? (size >> 6) : 1024, w = (size & 0x3f) ? (size & 0x3f) : 64;
    int ash = con0 >> 12, bsh = con1 >> 12;
    int useA = con0 & 0x800, useB = con0 & 0x400, useC = con0 & 0x200, useD = con0 & 0x100, lf = con0 & 0xff;
    int desc = con1 & 2, efe = con1 & 0x10, ife = con1 & 8, fci = (con1 >> 2) & 1;
    int fill = (efe || ife) && desc;
    uint32_t afwm = R(0x44), alwm = R(0x46);
    #define PTR(hi) ((((uint32_t)R(hi) << 16) | R((hi) + 2)) & 0x7fffe)
    uint32_t cpt = PTR(0x48), bpt = PTR(0x4c), apt = PTR(0x50), dpt = PTR(0x54);
    #define SMOD(off) ((int32_t)(((int32_t)(R(off) ^ 0x8000) - 0x8000) & ~1))
    int32_t cmod = SMOD(0x60), bmod = SMOD(0x62), amod = SMOD(0x64), dmod = SMOD(0x66);
    uint32_t adat = R(0x74), bdat = R(0x72), cdat = R(0x70);
    if (AM.smooth_capture)
        smooth_blit(con0, con1, w, h, apt, bpt, cpt, dpt, amod, bmod, cmod, dmod, afwm, alwm);
    if (AM.blitlog)     /* frame pc con0 con1 w h apt bpt cpt dpt amod bmod cmod dmod afwm alwm */
        fprintf(AM.blitlog, "%d %x %04x %04x %d %d %x %x %x %x %d %d %d %d %04x %04x\n", AM.frame, PCS, con0, con1, w, h,
                apt, bpt, cpt, dpt, (int)amod, (int)bmod, (int)cmod, (int)dmod, afwm, alwm);
    int32_t step = desc ? -2 : 2;
    if (desc) { cmod = -cmod; bmod = -bmod; amod = -amod; dmod = -dmod; }
    uint32_t preva = 0, prevb = 0, bnew = bdat, lim = CHIP_MASK;
    for (int y = 0; y < h; y++) {
        int fc = fci;
        for (int x = 0; x < w; x++) {
            if (useA) { adat = apt < lim ? (uint32_t)(MEM[apt] << 8 | MEM[apt + 1]) : 0; apt = (apt + step) & 0x7fffe; }
            if (useB) { bnew = bpt < lim ? (uint32_t)(MEM[bpt] << 8 | MEM[bpt + 1]) : 0; bpt = (bpt + step) & 0x7fffe; }
            if (useC) { cdat = cpt < lim ? (uint32_t)(MEM[cpt] << 8 | MEM[cpt + 1]) : 0; cpt = (cpt + step) & 0x7fffe; }
            uint32_t a = adat;
            if (x == 0) a &= afwm;
            if (x == w - 1) a &= alwm;
            uint32_t av, bv;
            if (desc) { av = ((((uint64_t)a << 16) | preva) >> (16 - ash)) & 0xffff; bv = ((((uint64_t)bnew << 16) | prevb) >> (16 - bsh)) & 0xffff; }
            else { av = ((((uint64_t)preva << 16) | a) >> ash) & 0xffff; bv = ((((uint64_t)prevb << 16) | bnew) >> bsh) & 0xffff; }
            preva = a; prevb = bnew;
            uint32_t d = minterm(lf, av, bv, cdat) & 0xffff;
            if (fill) {
                uint32_t outw = 0;
                for (int i = 0; i < 16; i++) {
                    int bit = (d >> i) & 1, o;
                    if (ife) { o = bit | fc; if (bit) fc ^= 1; }
                    else { if (bit) fc ^= 1; o = fc; }
                    outw |= (uint32_t)o << i;
                }
                d = outw;
            }
            if (useD) { if (dpt < lim) { MEM[dpt] = (uint8_t)(d >> 8); MEM[dpt + 1] = (uint8_t)d; } dpt = (dpt + step) & 0x7fffe; }
        }
        if (useA) apt = (apt + amod) & 0x7fffe;
        if (useB) bpt = (bpt + bmod) & 0x7fffe;
        if (useC) cpt = (cpt + cmod) & 0x7fffe;
        if (useD) dpt = (dpt + dmod) & 0x7fffe;
    }
    AM.blits++; AM.blit_words += (uint64_t)w * h;
    uint32_t pv[4][2] = {{0x48, cpt}, {0x4c, bpt}, {0x50, apt}, {0x54, dpt}};
    for (int i = 0; i < 4; i++) { custom[pv[i][0] >> 1] = pv[i][1] >> 16; custom[(pv[i][0] + 2) >> 1] = pv[i][1] & 0xffff; }
    #undef R
}

/* ---------------- custom chips ---------------- */
static void audio_log(int reg, int val);
static int setclr(int cur, int v) { return (v & 0x8000) ? (cur | (v & 0x7fff)) : (cur & ~v & 0x7fff); }

static uint32_t creg_read(int r) {
    uint64_t c = CYCLES % FRAME; uint32_t line = (uint32_t)(c / SCAN), hpos = (uint32_t)(c % SCAN);
    switch (r) {
    case 0x002: return (dmacon & 0x07ff) | 0x2000;
    case 0x004: return ((line >> 8) & 1) | (lof ? 0x8000 : 0);
    case 0x006: return ((line & 0xff) << 8) | ((hpos * 227 / SCAN) & 0xff);
    case 0x00a: return 0;
    case 0x00c: return AM.joy1;
    case 0x010: return adkcon;
    case 0x016: return 0xff00;
    case 0x01c: return intena;
    case 0x01e: return intreq;
    }
    return 0;
}
static void creg_write(int r, int v) {
    custom[r >> 1] = (uint16_t)v;
    if (r == 0x09a) intena = setclr(intena, v);
    else if (r == 0x09c) intreq = setclr(intreq, v);
    else if (r == 0x096) dmacon = setclr(dmacon, v);
    else if (r == 0x09e) adkcon = setclr(adkcon, v);
    else if (r == 0x058) { if (AM.opt_blit) blit(); intreq |= 0x40; }
    if (AM.opt_audio && ((r >= 0x0a0 && r < 0x0e0) || r == 0x096)) audio_log(r, r == 0x096 ? dmacon : v);
    if (AM.opt_display && is_display_reg(r) && dw_n < 8192) {
        dw[dw_n].line = cop_now >= 0 ? (int)(cop_now / SCAN) : (int)((CYCLES - frame_start) / SCAN); dw[dw_n].reg = (uint16_t)r;
        dw[dw_n].val = (uint16_t)(r == 0x096 ? dmacon : v); dw_n++;
    }
}

/* ---------------- bus ---------------- */
uint32_t bus_rb(uint32_t a) {
    a &= 0xffffff;
    if (a < CHIP) return MEM[a];
    if (a >= 0xbfd000 && a < 0xbff000) return cia_rw(a, 0, 0);
    if (a >= 0xdff000 && a < 0xdff200) { uint32_t v = creg_read(a & 0x1fe); return (a & 1) ? (v & 0xff) : (v >> 8); }
    return 0;
}
uint32_t bus_rw(uint32_t a) {
    a &= 0xffffff;
    if (a < CHIP - 1) return MEM[a] << 8 | MEM[a + 1];
    if (a >= 0xdff000 && a < 0xdff200) return creg_read(a & 0x1fe);
    return bus_rb(a) << 8 | bus_rb(a + 1);
}
uint32_t bus_rl(uint32_t a) {
    a &= 0xffffff;
    if (a < CHIP - 3) return (uint32_t)MEM[a] << 24 | MEM[a + 1] << 16 | MEM[a + 2] << 8 | MEM[a + 3];
    return bus_rw(a) << 16 | bus_rw(a + 2);
}
void bus_wb(uint32_t a, uint8_t v) {
    a &= 0xffffff;
    if (a < CHIP) { MEM[a] = v; return; }
    if (a >= 0xbfd000 && a < 0xbff000) { cia_rw(a, v, 1); return; }
    if (a >= 0xdff000 && a < 0xdff200) {
        int r = a & 0x1fe, cur = custom[r >> 1];
        creg_write(r, (a & 1) ? ((cur & 0xff00) | v) : ((v << 8) | (cur & 0xff)));
    }
}
void bus_ww(uint32_t a, uint16_t v) {
    a &= 0xffffff;
    if (a < CHIP - 1) { MEM[a] = v >> 8; MEM[a + 1] = (uint8_t)v; return; }
    if (a >= 0xdff000 && a < 0xdff200) { creg_write(a & 0x1fe, v); return; }
    bus_wb(a, v >> 8); bus_wb(a + 1, v & 0xff);
}
void bus_wl(uint32_t a, uint32_t v) {
    a &= 0xffffff;
    if (a < CHIP - 3) { MEM[a] = v >> 24; MEM[a + 1] = (uint8_t)(v >> 16); MEM[a + 2] = (uint8_t)(v >> 8); MEM[a + 3] = (uint8_t)v; return; }
    bus_ww(a, v >> 16); bus_ww(a + 2, v & 0xffff);
}

/* ---------------- copper (port of copper_restart / copper_run) ---------------- */
static void copper_restart(void) {
    cop_pc = (((uint32_t)custom[0x40] << 16) | custom[0x41]) & 0x7fffe;
    cop_line = 0; cop_wait = -1; cop_halt = 0; cop_count = 0;
}
static void copper_run(void) {
    int now = (int)((CYCLES - frame_start) / SCAN);
    while (!cop_halt) {
        if (cop_wait >= 0) {
            if (now < cop_wait) return;
            cop_line = cop_wait; cop_wait = -1;
        }
        cop_pc &= CHIP_MASK & ~1u; if (cop_count >= 3000 || cop_pc >= CHIP_MASK - 3) { cop_halt = 1; return; }
        cop_count++;
        uint32_t pc = cop_pc;
        uint32_t w1 = MEM[pc] << 8 | MEM[pc + 1], w2 = MEM[pc + 2] << 8 | MEM[pc + 3];
        cop_pc = pc + 4;
        if (!(w1 & 1)) {
            int reg = w1 & 0x1fe;
            if (reg < 0x20 || (reg < 0x40 && !(custom[0x2e >> 1] & 2))) { cop_halt = 1; return; }
            if (reg == 0x08a) { cop_pc = (((uint32_t)custom[0x42] << 16) | custom[0x43]) & 0x7fffe; continue; }
            if (reg == 0x088) { cop_pc = (((uint32_t)custom[0x40] << 16) | custom[0x41]) & 0x7fffe; continue; }
            if (reg >= 0xe0 && reg < 0xf0) {
                int pl = (reg - 0xe0) / 4;
                if (!(first_bp[pl] & 0x80000000u)) {
                    if (reg & 2) first_bp[pl] = (first_bp[pl] & 0xffff0000u) | w2 | 0x80000000u;
                    else first_bp[pl] = (first_bp[pl] & 0xffff) | (w2 << 16);
                }
            }
            cop_now = (int64_t)cop_line * SCAN;
            creg_write(reg, (int)w2);
            cop_now = -1;
        } else {
            if (w1 == 0xffff && w2 == 0xfffe) { cop_halt = 1; return; }
            if (w2 & 1) continue;
            int l = (int)(w1 >> 8);
            if (cop_line > 0xff) l |= 0x100;
            if (l < cop_line) continue;
            if (l >= 312) { cop_halt = 1; return; }
            cop_wait = l;
        }
    }
}

/* ---------------- display (port of display.py) ---------------- */
static void display_apply_only(void) {
    /* stable sort by line (insertion sort; lists are short and nearly sorted) */
    for (int i = 1; i < dw_n; i++) { DispW t = dw[i]; int j = i - 1; while (j >= 0 && dw[j].line > t.line) { dw[j + 1] = dw[j]; j--; } dw[j + 1] = t; }
}
static void display_consume(void) {
    display_apply_only();
    for (int i = 0; i < dw_n; i++) { if (dw[i].reg == 0x096) ddmacon = dw[i].val; else dregs[dw[i].reg] = dw[i].val; }
    dw_n = 0;
}
uint32_t DISP_LINE_PTR[256];            /* plane-0 address fetched for each output line (0 = no bitplanes) */
uint8_t DISP_LINE_PAL[256][32][3];      /* palette in effect on each output line */
/* Display: one picture per frame at hi-res width (640 x 256; a lo-res pixel is two output pixels).
   Bitplanes (lo-res / hi-res, 1-6 planes, extra-half-brite, dual playfield, fine scroll, modulos),
   hardware sprites (DMA, attached pairs, playfield priorities). Interlaced screens show the current field. */
typedef struct { uint32_t pt; int state, vstart, vstop, hstart, attach; uint16_t da, db; int armed; } SprSt;
static void col12(int c, uint8_t *o) { o[0] = (uint8_t)(((c >> 8) & 15) * 17); o[1] = (uint8_t)(((c >> 4) & 15) * 17); o[2] = (uint8_t)((c & 15) * 17); }
void display_render(uint8_t *rgb /* 640*256*3 */) {
    display_apply_only();
    int ei = 0;
    static uint8_t row[2048];            /* hi-res pixel colour index per output column, by bitplane */
    static uint8_t pfmask[2048];         /* 1 = playfield 1 pixel non-zero, 2 = playfield 2 non-zero */
    SprSt sp[8]; memset(sp, 0, sizeof sp);
    for (int i = 0; i < 8; i++) sp[i].state = 0;
    for (int line = 0; line < 313; line++) {
        while (ei < dw_n && dw[ei].line <= line) {
            int r = dw[ei].reg; uint16_t v = dw[ei].val;
            if (r == 0x096) ddmacon = v; else dregs[r] = v;
            if (r >= 0x120 && r < 0x140) { int n = (r - 0x120) >> 2; sp[n].pt = (((uint32_t)dregs[0x120 + n * 4] << 16) | dregs[0x122 + n * 4]) & 0x7fffe; sp[n].state = 1; }
            if (r >= 0x140 && r < 0x180) {     /* CPU / copper written sprite registers */
                int n = (r - 0x140) >> 3, k = (r >> 1) & 3;
                if (k == 0) { sp[n].vstart = (sp[n].vstart & 0x100) | (v >> 8); sp[n].hstart = (sp[n].hstart & 1) | ((v & 0xff) << 1); }
                else if (k == 1) { sp[n].vstop = (v >> 8) | ((v & 2) << 7); sp[n].vstart = (sp[n].vstart & 0xff) | ((v & 4) << 6); sp[n].hstart = (sp[n].hstart & 0x1fe) | (v & 1); sp[n].attach = (v >> 7) & 1; sp[n].armed = 0; }
                else if (k == 2) { sp[n].da = v; sp[n].armed = 1; }
                else sp[n].db = v;
            }
            ei++;
        }
        /* sprite DMA: control words at the top of the frame and after each sprite, then one data pair per line */
        int sprdma = (ddmacon & 0x220) == 0x220;
        for (int n = 0; n < 8 && sprdma; n++) {
            SprSt *q = &sp[n];
            if (line < 0x19) continue;
            if (q->state == 1) {           /* fetch POS/CTL */
                uint16_t pos = (uint16_t)(MEM[q->pt] << 8 | MEM[q->pt + 1]), ctl = (uint16_t)(MEM[q->pt + 2] << 8 | MEM[q->pt + 3]);
                q->pt = (q->pt + 4) & 0x7fffe;
                q->vstart = (pos >> 8) | ((ctl & 4) << 6); q->vstop = (ctl >> 8) | ((ctl & 2) << 7);
                q->hstart = ((pos & 0xff) << 1) | (ctl & 1); q->attach = (ctl >> 7) & 1;
                q->state = (pos == 0 && ctl == 0) ? 3 : 2; q->armed = 0;
            }
            if (q->state == 2) {
                if (line >= q->vstart && line < q->vstop) {
                    q->da = (uint16_t)(MEM[q->pt] << 8 | MEM[q->pt + 1]); q->db = (uint16_t)(MEM[q->pt + 2] << 8 | MEM[q->pt + 3]);
                    q->pt = (q->pt + 4) & 0x7fffe; q->armed = 1;
                } else q->armed = 0;
                if (line + 1 >= q->vstop && line >= q->vstart) q->state = 1;
            }
        }
        int diws = dregs[0x08e], diwe = dregs[0x090];
        int vstart = diws >> 8, vstop = (diwe >> 8) | ((diwe & 0x8000) ? 0 : 0x100);
        int hstart = diws & 0xff, hstop = (diwe & 0xff) | 0x100;
        int con0 = dregs[0x100], nplanes = (con0 >> 12) & 7, hires = (con0 >> 15) & 1, dual = (con0 >> 10) & 1;
        if (nplanes > 6) nplanes = 6;
        int active = (ddmacon & 0x300) == 0x300 && vstart <= line && line < vstop && nplanes;
        int rowlen = 0; double first = 0; uint32_t line_fetch = 0;
        if (active) {
            line_fetch = (((uint32_t)dregs[0x0e0] << 16) | dregs[0x0e2]) & 0x7fffe;
            int ddfs = dregs[0x092] & 0xfc, ddfe = dregs[0x094] & 0xfc;
            int words = hires ? (ddfe - ddfs) / 4 + 2 : (ddfe - ddfs) / 8 + 1;
            if (words < 0) words = 0; if (words > 64) words = 64;
            rowlen = words * 16 * (hires ? 1 : 2);          /* in hi-res pixels */
            memset(row, 0, (size_t)rowlen + 64); memset(pfmask, 0, (size_t)rowlen + 64);
            for (int p = 0; p < nplanes; p++) {
                int hi = 0x0e0 + 4 * p;
                uint32_t ptr = (((uint32_t)dregs[hi] << 16) | dregs[hi + 2]) & 0x7fffe;
                int delay = (dregs[0x102] >> ((p % 2 == 0) ? 0 : 4)) & 15;     /* lo-res pixels */
                int bits = words * 16;
                for (int b = 0; b < bits; b++) {
                    uint8_t by = MEM[(ptr + (uint32_t)(b >> 3)) & CHIP_MASK];
                    if (!((by >> (7 - (b & 7))) & 1)) continue;
                    int x0 = hires ? b + delay * 2 : (b + delay) * 2, w = hires ? 1 : 2;
                    for (int k = 0; k < w; k++) { int x = x0 + k; if (x < rowlen + 64) { row[x] |= (uint8_t)(1 << p); pfmask[x] |= (uint8_t)(dual ? ((p & 1) ? 2 : 1) : 1); } }
                }
                int mod = (int16_t)dregs[(p % 2 == 0) ? 0x108 : 0x10a];
                ptr = (ptr + (uint32_t)(words * 2) + (uint32_t)mod) & 0x7fffe;
                dregs[hi] = (uint16_t)(ptr >> 16); dregs[hi + 2] = (uint16_t)(ptr & 0xffff);
            }
            first = hires ? ddfs * 2 + 9 : ddfs * 2 + 17;              /* lo-res coordinate of the first fetched pixel */
        }
        if (line >= 0x2c && line < 0x2c + 256) {
            int y = line - 0x2c;
            uint8_t pal[64][3];
            for (int i = 0; i < 32; i++) col12(dregs[0x180 + 2 * i], pal[i]);
            for (int i = 0; i < 32; i++) for (int c = 0; c < 3; c++) pal[32 + i][c] = (uint8_t)(pal[i][c] / 2);   /* extra half-brite */
            uint8_t (*cols)[3] = DISP_LINE_PAL[y]; memcpy(cols, pal, 32 * 3);
            DISP_LINE_PTR[y] = line_fetch;
            int con2 = dregs[0x104], pf1p = con2 & 7, pf2p = (con2 >> 3) & 7, pf2pri = con2 & 0x40;
            for (int x = 0; x < 640; x++) {
                double xs = 0x81 + x * 0.5;                           /* lo-res coordinate of this output pixel */
                int ci = 0, pm = 0;
                int src = (int)((xs - first) * 2);
                if (rowlen && src >= 0 && src < rowlen && xs >= hstart && xs < hstop) {
                    uint8_t v = row[src]; pm = pfmask[src];
                    if (dual) {
                        int p1 = (v & 1) | ((v >> 1) & 2) | ((v >> 2) & 4), p2 = ((v >> 1) & 1) | ((v >> 2) & 2) | ((v >> 3) & 4);
                        if (p2 && (!p1 || pf2pri)) ci = p2 + 8; else ci = p1;
                        pm = (p1 ? 1 : 0) | (p2 ? 2 : 0);
                    } else ci = nplanes == 6 ? (v & 63) : (v & 31);
                }
                /* sprites (lo-res pixels; pairs 0/1 .. 6/7, lower numbers in front) */
                int sc = -1;
                if (xs >= hstart && xs < hstop)
                for (int n = 0; n < 8 && sc < 0; n += 2) {
                    int pair = n >> 1, val = 0;
                    for (int k = 0; k < 2; k++) {
                        SprSt *q = &sp[n + k]; if (!q->armed) continue;
                        int dx = (int)xs - (q->hstart + 1); if (dx < 0 || dx > 15) continue;
                        int bit = 15 - dx, v2 = ((q->da >> bit) & 1) | (((q->db >> bit) & 1) << 1);
                        if (sp[n + 1].attach) val |= v2 << (2 * k);
                        else if (v2 && !val) val = v2 | (k << 4);
                    }
                    if (sp[n + 1].attach) { if (val) sc = 16 + val; }
                    else if (val & 3) sc = 16 + pair * 4 + (val & 3);
                    if (sc >= 0) {           /* behind the playfield? */
                        int behind = 0;
                        if (dual) { if ((pm & 1) && pair >= pf1p) behind = 1; if ((pm & 2) && pair >= pf2p) behind = 1; }
                        else if (pm && pair >= pf2p) behind = 1;
                        if (behind) sc = -2;
                    }
                }
                if (sc >= 0) ci = sc;
                uint8_t *o = rgb + ((size_t)y * 640 + x) * 3; o[0] = pal[ci][0]; o[1] = pal[ci][1]; o[2] = pal[ci][2];
            }
        }
    }
    dw_n = 0;
}

/* ---------------- Paula audio (native only; not CPU-visible, so lockstep is unaffected) ---------------- */
#define PAULA_CLOCK 3546895.0
typedef struct { int cyc; uint16_t reg, val; } AudW;
static AudW aw[4096]; static int aw_n = 0;
typedef struct {
    uint32_t lc, len, per, vol;          /* registers */
    uint32_t pt; uint32_t left;          /* playback pointer / words left in current block */
    double phase; int on; int8_t s0, s1; int byte;   /* phase within current byte, current/next sample */
} Voice;
static Voice vc[4]; static int a_dmacon = 0; static double lp_l = 0, lp_r = 0;
static void audio_log(int reg, int val) {
    if (aw_n < 4096) { aw[aw_n].cyc = cop_now >= 0 ? (int)cop_now : (int)(CYCLES - frame_start); aw[aw_n].reg = (uint16_t)reg; aw[aw_n].val = (uint16_t)val; aw_n++; }
}
static int8_t voice_fetch(Voice *v) {
    /* returns next signed sample byte, reloading the block from the latched registers at the end */
    if (v->left == 0) { v->pt = v->lc & 0x7fffe; v->left = v->len ? v->len : 0x10000; }
    uint32_t a = (v->pt + (uint32_t)v->byte) & 0x7ffff;
    int8_t s = (int8_t)MEM[a & CHIP_MASK];
    if (++v->byte == 2) { v->byte = 0; v->pt += 2; v->left--; }
    return s;
}
static void audio_apply(int reg, int val) {
    if (reg == 0x096) {                                   /* new DMACON value */
        for (int ch = 0; ch < 4; ch++) {
            int was = (a_dmacon & 0x200) && (a_dmacon & (1 << ch)), now = (val & 0x200) && (val & (1 << ch));
            if (now && !was) { Voice *v = &vc[ch]; v->on = 1; v->left = 0; v->byte = 0; v->phase = 0; v->s0 = voice_fetch(v); v->s1 = voice_fetch(v); }
            if (!now && was) vc[ch].on = 0;
        }
        a_dmacon = val; return;
    }
    int ch = (reg - 0xa0) >> 4, r = (reg - 0xa0) & 0xf; Voice *v = &vc[ch];
    switch (r) {
    case 0x0: v->lc = (v->lc & 0xffff) | ((uint32_t)val << 16); break;
    case 0x2: v->lc = (v->lc & 0xffff0000u) | (uint32_t)val; break;
    case 0x4: v->len = (uint32_t)val; break;
    case 0x6: v->per = (uint32_t)val; break;
    case 0x8: v->vol = (uint32_t)(val & 0x7f) > 64 ? 64 : (uint32_t)(val & 0x7f); break;
    }
}
/* render one frame of audio: n stereo frames (L,R int16) at rate hz */
void audio_render(int16_t *out, int n, int hz) {
    int ei = 0;
    const double k = 1.0 - exp(-2.0 * 3.14159265 * 4500.0 / hz);   /* A500 fixed filter, ~4.5 kHz one-pole */
    for (int i = 0; i < n; i++) {
        int cyc_here = (int)((int64_t)i * FRAME / n);
        while (ei < aw_n && aw[ei].cyc <= cyc_here) { audio_apply(aw[ei].reg, aw[ei].val); ei++; }
        double mix[2] = {0, 0};
        for (int ch = 0; ch < 4; ch++) {
            Voice *v = &vc[ch];
            if (!v->on) continue;
            uint32_t per = v->per < 124 ? 124 : v->per;
            double step = PAULA_CLOCK / per / hz;          /* source samples per output sample */
            double s = v->s0 + (v->s1 - v->s0) * v->phase;  /* linear interpolation */
            mix[(ch == 0 || ch == 3) ? 0 : 1] += s * v->vol;
            v->phase += step;
            while (v->phase >= 1.0) { v->phase -= 1.0; v->s0 = v->s1; v->s1 = voice_fetch(v); }
        }
        /* A500-style fixed output filter (~4.5 kHz one-pole) and a little channel blend */
        double l = mix[0] * 0.75 + mix[1] * 0.25, r = mix[1] * 0.75 + mix[0] * 0.25;
        lp_l += (l - lp_l) * k; lp_r += (r - lp_r) * k;
        int L = (int)(lp_l * 2.4), R = (int)(lp_r * 2.4);
        out[2 * i] = (int16_t)(L > 32767 ? 32767 : L < -32768 ? -32768 : L);
        out[2 * i + 1] = (int16_t)(R > 32767 ? 32767 : R < -32768 ? -32768 : R);
    }
    while (ei < aw_n) { audio_apply(aw[ei].reg, aw[ei].val); ei++; }
    aw_n = 0;
}

/* ---------------- frame events ---------------- */
static void update_time(void) {
    uint64_t e = CYCLES / 10;
    int64_t d = (int64_t)(e - last_e);
    if (d > 0) {
        last_e = e;
        if (cia_tick(&ciaa, d)) intreq |= 0x0008;
        if (cia_tick(&ciab, d)) intreq |= 0x2000;
    }
}
static int ipl(void) {
    if (!(intena & 0x4000)) return 0;
    int p = intena & intreq & 0x3fff;
    if (!p) return 0;
    if (p & 0x2000) return 6;
    if (p & 0x1800) return 5;
    if (p & 0x0780) return 4;
    if (p & 0x0070) return 3;
    if (p & 0x0008) return 2;
    return 1;
}
static void vblank(void) {
    lof = (custom[0x100 >> 1] & 4) ? !lof : 1;
    if (AM.smooth_capture) {
        smooth_frame_end(AM.frame);
        if (AM.smooth_selftest && smooth_update(0)->frame == AM.frame && smooth_update(0)->nrows) {
            long d = smooth_selftest();
            if (d >= 0) { AM.st_updates++; if (d) { AM.st_bad++; AM.st_pixels += d; } }
        }
    }
    if (AM.opt_audio) { audio_render(AM.audio, AM.audio_n, AM.audio_hz); if (AM.on_audio) AM.on_audio(AM.audio, AM.audio_n); }
    if (AM.opt_display) {
        if (AM.on_frame) AM.on_frame(AM.frame); else display_consume();
    }
    AM.frame++;
    if (AM.displog)        /* previous frame: first BPL1PT..BPL4PT written by its copper list */
        fprintf(AM.displog, "%d %x %x %x %x\n", AM.frame - 1, first_bp[0] & 0x7ffff, first_bp[1] & 0x7ffff, first_bp[2] & 0x7ffff, first_bp[3] & 0x7ffff);
    memset(first_bp, 0, sizeof first_bp);
    frame_start = CYCLES;
    copper_restart();
    intreq |= 0x0020;
    ciaa.tod = (ciaa.tod + 1) & 0xffffff;
    for (int ch = 0; ch < 4; ch++) if ((dmacon & 0x200) && (dmacon & (1 << ch))) intreq |= 0x80 << ch;
    if (AM.kb_n > AM.kb_i && AM.frame % 3 == 0) {
        int code = AM.kbq[AM.kb_i++];
        if (AM.kb_i == AM.kb_n) AM.kb_i = AM.kb_n = 0;     /* queue drained: reuse the buffer */
        ciaa.sdr = (~((code << 1) | (code >> 7))) & 0xff;
        ciaa.icr |= 8;
        if (ciaa.mask & 8) intreq |= 0x0008;
    }
}
void display_skip(void) { display_consume(); }

int rt_end_batch(void) {
    int changed = 0;
    update_time();
    if (CYCLES >= next_vb) {
        next_vb += FRAME;
        vblank();
        if (AM.on_input) AM.on_input(AM.frame);
    }
    copper_run();
    int lvl = ipl();
    if (lvl && (lvl > IPL || lvl == 7)) {
        if (getenv("RI_IRQLOG")) { uint32_t vec = rd32((uint32_t)(24 + lvl) * 4); static int n; if (vec < 0x400 && n++ < 10) fprintf(stderr, "IRQ level %d -> vector %06x (intena %04x intreq %04x) frame %d pc %06x\n", lvl, vec, intena, intreq, AM.frame, PC); }
        STOPPED = 0; exception(24 + lvl, PC); IPL = lvl; changed = 1;
    }
    if (AM.frame >= AM.max_frames) return 2;
    return changed;
}

/* ---------------- machine snapshots (taken only between frames, when cpu_run has returned) ---------------- */
typedef struct { uint8_t *p; size_t n, cap; } Buf;
static void put(Buf *b, const void *d, size_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2; b->p = realloc(b->p, b->cap); }
    memcpy(b->p + b->n, d, n); b->n += n;
}
#define PUT(x) put(&b, &(x), sizeof(x))
#define STATE_MAGIC 0x52494d31u      /* "RIM1" */
size_t amiga_state_save(uint8_t **out) {
    Buf b = {0};
    uint32_t magic = STATE_MAGIC, ver = 2, sizes = (uint32_t)(sizeof(CIA) << 16 | sizeof(Voice));
    PUT(magic); PUT(ver); PUT(sizes);
    PUT(D); PUT(A); PUT(PC); PUT(USP); PUT(SSP);
    PUT(XF); PUT(NF); PUT(ZF); PUT(VF); PUT(CF); PUT(SF); PUT(TF); PUT(IPL); PUT(STOPPED);
    PUT(CYCLES); PUT(ICOUNT); PUT(BATCH); PUT(OPT_LIVES); PUT(OPT_ISLAND);
    put(&b, MEM, CHIP);
    PUT(ciaa); PUT(ciab); PUT(custom); PUT(intena); PUT(intreq); PUT(dmacon); PUT(adkcon);
    PUT(last_e); PUT(next_vb); PUT(frame_start);
    PUT(cop_pc); PUT(cop_line); PUT(cop_wait); PUT(cop_halt); PUT(cop_count);
    PUT(dw_n); put(&b, dw, sizeof(DispW) * (size_t)dw_n); PUT(dregs); PUT(ddmacon);
    PUT(aw_n); put(&b, aw, sizeof(AudW) * (size_t)aw_n); PUT(vc); PUT(a_dmacon); PUT(lp_l); PUT(lp_r);
    PUT(AM.frame); PUT(AM.fire); PUT(AM.joy1);
    *out = b.p; return b.n;
}
typedef struct { const uint8_t *p; size_t n, i; int bad; } Rd;
static void get(Rd *r, void *d, size_t n) { if (r->i + n > r->n) { r->bad = 1; return; } memcpy(d, r->p + r->i, n); r->i += n; }
#define GET(x) get(&r, &(x), sizeof(x))
int amiga_state_load(const uint8_t *data, size_t n) {
    Rd r = {data, n, 0, 0};
    uint32_t magic, ver, sizes;
    GET(magic); GET(ver); GET(sizes);
    if (r.bad || magic != STATE_MAGIC || ver != 2 || sizes != (uint32_t)(sizeof(CIA) << 16 | sizeof(Voice))) return 0;
    GET(D); GET(A); GET(PC); GET(USP); GET(SSP);
    GET(XF); GET(NF); GET(ZF); GET(VF); GET(CF); GET(SF); GET(TF); GET(IPL); GET(STOPPED);
    GET(CYCLES); GET(ICOUNT); GET(BATCH); GET(OPT_LIVES); GET(OPT_ISLAND);
    get(&r, MEM, CHIP);
    GET(ciaa); GET(ciab); GET(custom); GET(intena); GET(intreq); GET(dmacon); GET(adkcon);
    GET(last_e); GET(next_vb); GET(frame_start);
    GET(cop_pc); GET(cop_line); GET(cop_wait); GET(cop_halt); GET(cop_count); if (cop_pc >= CHIP) return 0;
    GET(dw_n); if (dw_n < 0 || dw_n > 8192) return 0; get(&r, dw, sizeof(DispW) * (size_t)dw_n); GET(dregs); GET(ddmacon);
    GET(aw_n); if (aw_n < 0 || aw_n > 4096) return 0; get(&r, aw, sizeof(AudW) * (size_t)aw_n); GET(vc); GET(a_dmacon); GET(lp_l); GET(lp_r);
    GET(AM.frame); GET(AM.fire); GET(AM.joy1);
    AM.kb_n = AM.kb_i = 0;
    return !r.bad;
}
int amiga_island(void) { return -1; }

/* ---------------- setup ---------------- */
int amiga_init(const uint8_t *slave, size_t slave_len) {
    memset(MEM, 0, sizeof MEM);
    IMG_BASE = 0; IMG_END = CHIP;
    free(EXECUTED); EXECUTED = calloc(CHIP, 1);
    smooth_reset();
    /* full machine reset so the game can be started again from the menu */
    memset(custom, 0, sizeof custom);
    intena = 0x4000; intreq = 0; dmacon = 0x0200; adkcon = 0;
    last_e = 0; next_vb = FRAME; frame_start = 0;
    cop_pc = 0; cop_line = 0; cop_wait = -1; cop_halt = 1; cop_count = 0; memset(first_bp, 0, sizeof first_bp); dw_n = 0; memset(dregs, 0, sizeof dregs); ddmacon = 0;
    aw_n = 0; memset(vc, 0, sizeof vc); a_dmacon = 0; lp_l = lp_r = 0;
    memset(D, 0, sizeof D); memset(A, 0, sizeof A);
    XF = NF = ZF = VF = CF = TF = STOPPED = 0; CYCLES = ICOUNT = 0; INTERP_COUNT = 0; BATCH = 0;
    memset(&ciaa, 0, sizeof ciaa); memset(&ciab, 0, sizeof ciab);
    ciaa.pra = 0xfc; ciab.pra = 0xff; ciaa.prb = ciab.prb = 0xff;
    ciaa.ta = ciaa.tb = ciaa.la = ciaa.lb = 0xffff; ciab.ta = ciab.tb = ciab.la = ciab.lb = 0xffff;
    return whd_boot(slave, slave_len);
}

/* Run-ahead: run one extra frame from the current state with the same input, keep its picture (and the
   speculative motion-capture history), then put the machine back exactly as it was. The picture shown is
   therefore one frame ahead of the real game: input shows up on screen a frame sooner. */

void amiga_run_ahead(void) {
    uint8_t *snap; size_t n = amiga_state_save(&snap);
    static int kbq[4096]; int kb_n = AM.kb_n, kb_i = AM.kb_i; memcpy(kbq, AM.kbq, sizeof kbq);
    void (*aud)(const int16_t *, int) = AM.on_audio; void (*inp)(int) = AM.on_input;
    int16_t audio[2 * 2048]; memcpy(audio, AM.audio, sizeof audio);
    AM.on_audio = NULL; AM.on_input = NULL;
    if (AM.smooth_capture) smooth_spec_begin();
    AM.max_frames = AM.frame + 1; cpu_run();
    smooth_use(0);
    amiga_state_load(snap, n); free(snap);
    AM.on_audio = aud; AM.on_input = inp; AM.kb_n = kb_n; AM.kb_i = kb_i; memcpy(AM.kbq, kbq, sizeof kbq);
    memcpy(AM.audio, audio, sizeof audio);
}

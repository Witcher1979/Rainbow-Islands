/* Zilog Z80 CPU (see z80.h). */
#include "z80.h"
#include <string.h>

enum { CF = 1, NF = 2, PF = 4, XF = 8, HF = 16, YF = 32, ZF = 64, SF = 128 };
static uint8_t SZP[256], SZ[256];
static int tables_ready;
static void init_tables(void) {
    for (int i = 0; i < 256; i++) {
        int p = 0; for (int k = 0; k < 8; k++) p ^= (i >> k) & 1;
        SZ[i] = (uint8_t)((i & (SF | YF | XF)) | (i ? 0 : ZF));
        SZP[i] = (uint8_t)(SZ[i] | (p ? 0 : PF));
    }
    tables_ready = 1;
}

#define RD(a) z->rd(z->ctx, (uint16_t)(a))
#define WR(a, v) z->wr(z->ctx, (uint16_t)(a), (uint8_t)(v))
static uint8_t fetch(Z80 *z) { uint8_t v = RD(z->pc); z->pc++; return v; }
static uint16_t fetch16(Z80 *z) { uint16_t v = RD(z->pc); v |= (uint16_t)(RD(z->pc + 1) << 8); z->pc += 2; return v; }
static uint16_t rd16(Z80 *z, uint16_t a) { return (uint16_t)(RD(a) | RD((uint16_t)(a + 1)) << 8); }
static void wr16(Z80 *z, uint16_t a, uint16_t v) { WR(a, v & 0xff); WR((uint16_t)(a + 1), v >> 8); }
static void push(Z80 *z, uint16_t v) { z->sp -= 2; wr16(z, z->sp, v); }
static uint16_t pop(Z80 *z) { uint16_t v = rd16(z, z->sp); z->sp += 2; return v; }

#define BC ((uint16_t)(z->b << 8 | z->c))
#define DE ((uint16_t)(z->d << 8 | z->e))
#define HL ((uint16_t)(z->h << 8 | z->l))
#define SETBC(v) do { uint16_t _v = (uint16_t)(v); z->b = (uint8_t)(_v >> 8); z->c = (uint8_t)_v; } while (0)
#define SETDE(v) do { uint16_t _v = (uint16_t)(v); z->d = (uint8_t)(_v >> 8); z->e = (uint8_t)_v; } while (0)
#define SETHL(v) do { uint16_t _v = (uint16_t)(v); z->h = (uint8_t)(_v >> 8); z->l = (uint8_t)_v; } while (0)

/* index mode: 0 = HL, 1 = IX, 2 = IY */
static uint16_t getxy(Z80 *z, int m) { return m == 0 ? HL : m == 1 ? z->ix : z->iy; }
static void setxy(Z80 *z, int m, uint16_t v) { if (m == 0) SETHL(v); else if (m == 1) z->ix = v; else z->iy = v; }

/* 8-bit register by number (6 = memory operand handled by caller); in index mode H/L mean IXH/IXL */
static uint8_t getr(Z80 *z, int r, int m) {
    switch (r) {
    case 0: return z->b; case 1: return z->c; case 2: return z->d; case 3: return z->e;
    case 4: return m == 0 ? z->h : (uint8_t)(getxy(z, m) >> 8);
    case 5: return m == 0 ? z->l : (uint8_t)getxy(z, m);
    case 7: return z->a;
    }
    return 0;
}
static void setr(Z80 *z, int r, int m, uint8_t v) {
    switch (r) {
    case 0: z->b = v; break; case 1: z->c = v; break; case 2: z->d = v; break; case 3: z->e = v; break;
    case 4: if (m == 0) z->h = v; else setxy(z, m, (uint16_t)((getxy(z, m) & 0xff) | v << 8)); break;
    case 5: if (m == 0) z->l = v; else setxy(z, m, (uint16_t)((getxy(z, m) & 0xff00) | v)); break;
    case 7: z->a = v; break;
    }
}

/* ---- ALU ---- */
static void add8(Z80 *z, uint8_t v, int c) {
    int r = z->a + v + c;
    z->f = (uint8_t)(SZ[r & 0xff] | ((z->a ^ v ^ r) & HF) | ((~(z->a ^ v) & (z->a ^ r) & 0x80) ? PF : 0) | ((r >> 8) & CF));
    z->a = (uint8_t)r;
}
static void sub8(Z80 *z, uint8_t v, int c) {
    int r = z->a - v - c;
    z->f = (uint8_t)(SZ[r & 0xff] | NF | ((z->a ^ v ^ r) & HF) | (((z->a ^ v) & (z->a ^ r) & 0x80) ? PF : 0) | ((r >> 8) & CF));
    z->a = (uint8_t)r;
}
static void cp8(Z80 *z, uint8_t v) {
    int r = z->a - v;
    z->f = (uint8_t)((SZ[r & 0xff] & ~(YF | XF)) | (v & (YF | XF)) | NF | ((z->a ^ v ^ r) & HF) |
                     (((z->a ^ v) & (z->a ^ r) & 0x80) ? PF : 0) | ((r >> 8) & CF));
}
static void alu(Z80 *z, int op, uint8_t v) {
    switch (op) {
    case 0: add8(z, v, 0); break;
    case 1: add8(z, v, z->f & CF); break;
    case 2: sub8(z, v, 0); break;
    case 3: sub8(z, v, z->f & CF); break;
    case 4: z->a &= v; z->f = (uint8_t)(SZP[z->a] | HF); break;
    case 5: z->a ^= v; z->f = SZP[z->a]; break;
    case 6: z->a |= v; z->f = SZP[z->a]; break;
    case 7: cp8(z, v); break;
    }
}
static uint8_t inc8(Z80 *z, uint8_t v) {
    uint8_t r = (uint8_t)(v + 1);
    z->f = (uint8_t)((z->f & CF) | SZ[r] | ((v & 0xf) == 0xf ? HF : 0) | (v == 0x7f ? PF : 0));
    return r;
}
static uint8_t dec8(Z80 *z, uint8_t v) {
    uint8_t r = (uint8_t)(v - 1);
    z->f = (uint8_t)((z->f & CF) | NF | SZ[r] | ((v & 0xf) == 0 ? HF : 0) | (v == 0x80 ? PF : 0));
    return r;
}
static uint16_t add16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b;
    z->f = (uint8_t)((z->f & (SF | ZF | PF)) | (((a ^ b ^ r) >> 8) & HF) | ((r >> 16) & CF) | ((r >> 8) & (YF | XF)));
    return (uint16_t)r;
}
static uint16_t adc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b + (z->f & CF);
    z->f = (uint8_t)(((r >> 8) & (SF | YF | XF)) | ((r & 0xffff) ? 0 : ZF) | (((a ^ b ^ r) >> 8) & HF) |
                     ((~(a ^ b) & (a ^ r) & 0x8000) ? PF : 0) | ((r >> 16) & CF));
    return (uint16_t)r;
}
static uint16_t sbc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a - b - (z->f & CF);
    z->f = (uint8_t)(NF | ((r >> 8) & (SF | YF | XF)) | ((r & 0xffff) ? 0 : ZF) | (((a ^ b ^ r) >> 8) & HF) |
                     (((a ^ b) & (a ^ r) & 0x8000) ? PF : 0) | ((r >> 16) & CF));
    return (uint16_t)r;
}
static void daa(Z80 *z) {
    uint8_t a = z->a, c = z->f & CF, h = z->f & HF, n = z->f & NF, d = 0;
    if (h || (a & 0xf) > 9) d |= 0x06;
    if (c || a > 0x99) { d |= 0x60; c = CF; }
    uint8_t r = n ? (uint8_t)(a - d) : (uint8_t)(a + d);
    uint8_t hf = n ? (h && (a & 0xf) < 6 ? HF : 0) : ((a & 0xf) > 9 ? HF : 0);
    z->a = r; z->f = (uint8_t)(SZP[r] | c | n | hf);
}
static uint8_t rot(Z80 *z, int op, uint8_t v) {       /* CB 00-3F */
    uint8_t c, r;
    switch (op) {
    case 0: c = v >> 7; r = (uint8_t)(v << 1 | c); break;                 /* RLC */
    case 1: c = v & 1; r = (uint8_t)(v >> 1 | c << 7); break;             /* RRC */
    case 2: c = v >> 7; r = (uint8_t)(v << 1 | (z->f & CF)); break;       /* RL */
    case 3: c = v & 1; r = (uint8_t)(v >> 1 | (z->f & CF) << 7); break;   /* RR */
    case 4: c = v >> 7; r = (uint8_t)(v << 1); break;                     /* SLA */
    case 5: c = v & 1; r = (uint8_t)((v >> 1) | (v & 0x80)); break;       /* SRA */
    case 6: c = v >> 7; r = (uint8_t)(v << 1 | 1); break;                 /* SLL (undocumented) */
    default: c = v & 1; r = (uint8_t)(v >> 1); break;                     /* SRL */
    }
    z->f = (uint8_t)(SZP[r] | c);
    return r;
}
static int cond(Z80 *z, int cc) {
    switch (cc) {
    case 0: return !(z->f & ZF); case 1: return z->f & ZF; case 2: return !(z->f & CF); case 3: return z->f & CF;
    case 4: return !(z->f & PF); case 5: return z->f & PF; case 6: return !(z->f & SF); default: return z->f & SF;
    }
}

static const uint8_t CYC[256] = {
    4,10,7,6,4,4,7,4, 4,11,7,6,4,4,7,4,     8,10,7,6,4,4,7,4, 12,11,7,6,4,4,7,4,
    7,10,16,6,4,4,7,4, 7,11,16,6,4,4,7,4,   7,10,13,6,11,11,10,4, 7,11,13,6,4,4,7,4,
    4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,       4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,
    4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,       7,7,7,7,7,7,4,7, 4,4,4,4,4,4,7,4,
    4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,       4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,
    4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,       4,4,4,4,4,4,7,4, 4,4,4,4,4,4,7,4,
    5,10,10,10,10,11,7,11, 5,10,10,0,10,17,7,11,  5,10,10,11,10,11,7,11, 5,4,10,11,10,0,7,11,
    5,10,10,19,10,11,7,11, 5,4,10,4,10,0,7,11,    5,10,10,4,10,11,7,11, 5,6,10,4,10,0,7,11 };

static int exec_cb(Z80 *z, int m, int8_t disp) {
    if (m) {                                               /* DDCB/FDCB d op: memory operand, result copied to a register */
        uint16_t a = (uint16_t)(getxy(z, m) + disp);
        uint8_t op = fetch(z), v = RD(a);
        int x = op >> 6, y = (op >> 3) & 7, r = op & 7;
        if (x == 1) {
            z->f = (uint8_t)((z->f & CF) | HF | ((v & (1 << y)) ? 0 : (ZF | PF)) | ((y == 7 && (v & 0x80)) ? SF : 0) | ((a >> 8) & (YF | XF)));
            return 20;
        }
        uint8_t res = x == 0 ? rot(z, y, v) : x == 2 ? (uint8_t)(v & ~(1 << y)) : (uint8_t)(v | (1 << y));
        WR(a, res);
        if (r != 6) setr(z, r, 0, res);
        return 23;
    }
    uint8_t op = fetch(z);
    z->r = (uint8_t)((z->r & 0x80) | ((z->r + 1) & 0x7f));
    int x = op >> 6, y = (op >> 3) & 7, r = op & 7;
    uint8_t v = r == 6 ? RD(HL) : getr(z, r, 0);
    if (x == 1) {
        z->f = (uint8_t)((z->f & CF) | HF | ((v & (1 << y)) ? 0 : (ZF | PF)) | ((y == 7 && (v & 0x80)) ? SF : 0) | (v & (YF | XF)));
        return r == 6 ? 12 : 8;
    }
    uint8_t res = x == 0 ? rot(z, y, v) : x == 2 ? (uint8_t)(v & ~(1 << y)) : (uint8_t)(v | (1 << y));
    if (r == 6) { WR(HL, res); return 15; }
    setr(z, r, 0, res);
    return 8;
}

static int exec_ed(Z80 *z) {
    uint8_t op = fetch(z);
    z->r = (uint8_t)((z->r & 0x80) | ((z->r + 1) & 0x7f));
    int y = (op >> 3) & 7;
    if (op >= 0x40 && op < 0x80) {
        switch (op & 7) {
        case 0: { uint8_t v = z->in(z->ctx, BC); if (y != 6) setr(z, y, 0, v); z->f = (uint8_t)((z->f & CF) | SZP[v]); return 12; }
        case 1: z->out(z->ctx, BC, y == 6 ? 0 : getr(z, y, 0)); return 12;
        case 2: {
            uint16_t rr = (y >> 1) == 0 ? BC : (y >> 1) == 1 ? DE : (y >> 1) == 2 ? HL : z->sp;
            SETHL((y & 1) ? adc16(z, HL, rr) : sbc16(z, HL, rr)); return 15;
        }
        case 3: {
            uint16_t nn = fetch16(z); int p = y >> 1;
            if (y & 1) { uint16_t v = rd16(z, nn); if (p == 0) SETBC(v); else if (p == 1) SETDE(v); else if (p == 2) SETHL(v); else z->sp = v; }
            else wr16(z, nn, p == 0 ? BC : p == 1 ? DE : p == 2 ? HL : z->sp);
            return 20;
        }
        case 4: { uint8_t v = z->a; z->a = 0; sub8(z, v, 0); return 8; }          /* NEG */
        case 5: z->iff1 = z->iff2; z->pc = pop(z); return 14;                     /* RETN / RETI */
        case 6: z->im = (uint8_t)((y & 3) == 0 ? 0 : (y & 3) == 2 ? 1 : (y & 3) == 3 ? 2 : 0); return 8;
        case 7:
            switch (y) {
            case 0: z->i = z->a; return 9;
            case 1: z->r = z->a; return 9;
            case 2: z->a = z->i; z->f = (uint8_t)((z->f & CF) | SZ[z->a] | (z->iff2 ? PF : 0)); return 9;
            case 3: z->a = z->r; z->f = (uint8_t)((z->f & CF) | SZ[z->a] | (z->iff2 ? PF : 0)); return 9;
            case 4: { uint8_t m = RD(HL); WR(HL, (uint8_t)(z->a << 4 | m >> 4)); z->a = (uint8_t)((z->a & 0xf0) | (m & 0xf)); z->f = (uint8_t)((z->f & CF) | SZP[z->a]); return 18; }  /* RRD */
            case 5: { uint8_t m = RD(HL); WR(HL, (uint8_t)(m << 4 | (z->a & 0xf))); z->a = (uint8_t)((z->a & 0xf0) | (m >> 4)); z->f = (uint8_t)((z->f & CF) | SZP[z->a]); return 18; } /* RLD */
            default: return 8;
            }
        }
    }
    if (op >= 0xa0 && op <= 0xbb && (op & 7) <= 3 && y >= 4) {   /* block instructions */
        int dir = (y & 1) ? -1 : 1, rep = y >= 6;
        switch (op & 3) {
        case 0: {                                                  /* LDI/LDD/LDIR/LDDR */
            uint8_t v = RD(HL); WR(DE, v);
            SETHL(HL + dir); SETDE(DE + dir); SETBC(BC - 1);
            uint8_t n = (uint8_t)(v + z->a);
            z->f = (uint8_t)((z->f & (SF | ZF | CF)) | (BC ? PF : 0) | (n & XF) | ((n << 4) & YF));
            if (rep && BC) { z->pc -= 2; return 21; }
            return 16;
        }
        case 1: {                                                  /* CPI/CPD/CPIR/CPDR */
            uint8_t v = RD(HL); int r = z->a - v;
            SETHL(HL + dir); SETBC(BC - 1);
            z->f = (uint8_t)((z->f & CF) | NF | (SZ[r & 0xff] & ~(YF | XF)) | ((z->a ^ v ^ r) & HF) | (BC ? PF : 0));
            if (rep && BC && (r & 0xff)) { z->pc -= 2; return 21; }
            return 16;
        }
        case 2: {                                                  /* INI/IND/INIR/INDR */
            uint8_t v = z->in(z->ctx, BC); WR(HL, v); SETHL(HL + dir); z->b--;
            z->f = (uint8_t)(NF | SZ[z->b]);
            if (rep && z->b) { z->pc -= 2; return 21; }
            return 16;
        }
        case 3: {                                                  /* OUTI/OUTD/OTIR/OTDR */
            uint8_t v = RD(HL); z->b--; z->out(z->ctx, BC, v); SETHL(HL + dir);
            z->f = (uint8_t)(NF | SZ[z->b]);
            if (rep && z->b) { z->pc -= 2; return 21; }
            return 16;
        }
        }
    }
    return 8;                                                      /* undefined ED: NOP */
}

static int exec(Z80 *z, uint8_t op, int m) {
    int x = op >> 6, y = (op >> 3) & 7, zz = op & 7, p = y >> 1, q = y & 1;
    int cyc = CYC[op] + (m ? 4 : 0);
    int8_t d = 0;
    /* memory operand (HL) / (IX+d) */
    #define MADDR() (m ? (uint16_t)(getxy(z, m) + (d = (int8_t)fetch(z))) : HL)
    switch (x) {
    case 0:
        switch (zz) {
        case 0:
            switch (y) {
            case 0: break;                                                       /* NOP */
            case 1: { uint8_t t = z->a; z->a = z->a_; z->a_ = t; t = z->f; z->f = z->f_; z->f_ = t; } break;
            case 2: { int8_t e = (int8_t)fetch(z); z->b--; if (z->b) { z->pc = (uint16_t)(z->pc + e); cyc += 5; } } break;
            case 3: { int8_t e = (int8_t)fetch(z); z->pc = (uint16_t)(z->pc + e); } break;
            default: { int8_t e = (int8_t)fetch(z); if (cond(z, y - 4)) { z->pc = (uint16_t)(z->pc + e); cyc += 5; } } break;
            }
            break;
        case 1:
            if (q == 0) { uint16_t nn = fetch16(z); if (p == 0) SETBC(nn); else if (p == 1) SETDE(nn); else if (p == 2) setxy(z, m, nn); else z->sp = nn; }
            else { uint16_t rr = p == 0 ? BC : p == 1 ? DE : p == 2 ? getxy(z, m) : z->sp; setxy(z, m, add16(z, getxy(z, m), rr)); }
            break;
        case 2:
            switch (y) {
            case 0: WR(BC, z->a); break;
            case 1: z->a = RD(BC); break;
            case 2: WR(DE, z->a); break;
            case 3: z->a = RD(DE); break;
            case 4: wr16(z, fetch16(z), getxy(z, m)); break;
            case 5: setxy(z, m, rd16(z, fetch16(z))); break;
            case 6: WR(fetch16(z), z->a); break;
            case 7: z->a = RD(fetch16(z)); break;
            }
            break;
        case 3: {
            uint16_t v = p == 0 ? BC : p == 1 ? DE : p == 2 ? getxy(z, m) : z->sp;
            v = (uint16_t)(q ? v - 1 : v + 1);
            if (p == 0) SETBC(v); else if (p == 1) SETDE(v); else if (p == 2) setxy(z, m, v); else z->sp = v;
            break;
        }
        case 4: case 5:
            if (y == 6) { uint16_t a = MADDR(); WR(a, zz == 4 ? inc8(z, RD(a)) : dec8(z, RD(a))); if (m) cyc += 8; }
            else setr(z, y, m, zz == 4 ? inc8(z, getr(z, y, m)) : dec8(z, getr(z, y, m)));
            break;
        case 6:
            if (y == 6) { uint16_t a = MADDR(); WR(a, fetch(z)); if (m) cyc += 5; }
            else setr(z, y, m, fetch(z));
            break;
        case 7:
            switch (y) {
            case 0: { uint8_t c = z->a >> 7; z->a = (uint8_t)(z->a << 1 | c); z->f = (uint8_t)((z->f & (SF | ZF | PF)) | (z->a & (YF | XF)) | c); } break;
            case 1: { uint8_t c = z->a & 1; z->a = (uint8_t)(z->a >> 1 | c << 7); z->f = (uint8_t)((z->f & (SF | ZF | PF)) | (z->a & (YF | XF)) | c); } break;
            case 2: { uint8_t c = z->a >> 7; z->a = (uint8_t)(z->a << 1 | (z->f & CF)); z->f = (uint8_t)((z->f & (SF | ZF | PF)) | (z->a & (YF | XF)) | c); } break;
            case 3: { uint8_t c = z->a & 1; z->a = (uint8_t)(z->a >> 1 | (z->f & CF) << 7); z->f = (uint8_t)((z->f & (SF | ZF | PF)) | (z->a & (YF | XF)) | c); } break;
            case 4: daa(z); break;
            case 5: z->a = (uint8_t)~z->a; z->f = (uint8_t)((z->f & (SF | ZF | PF | CF)) | HF | NF | (z->a & (YF | XF))); break;
            case 6: z->f = (uint8_t)((z->f & (SF | ZF | PF)) | CF | (z->a & (YF | XF))); break;
            case 7: z->f = (uint8_t)(((z->f & (SF | ZF | PF | CF)) | ((z->f & CF) ? HF : 0) | (z->a & (YF | XF))) ^ CF); break;
            }
            break;
        }
        break;
    case 1:
        if (op == 0x76) { z->halted = 1; z->pc--; break; }               /* HALT: repeat until an interrupt */
        if (y == 6) { uint16_t a = MADDR(); WR(a, getr(z, zz, 0)); if (m) cyc += 8; }
        else if (zz == 6) { uint16_t a = MADDR(); setr(z, y, 0, RD(a)); if (m) cyc += 8; }
        else setr(z, y, m, getr(z, zz, m));
        break;
    case 2:
        if (zz == 6) { uint16_t a = MADDR(); alu(z, y, RD(a)); if (m) cyc += 8; }
        else alu(z, y, getr(z, zz, m));
        break;
    case 3:
        switch (zz) {
        case 0: if (cond(z, y)) { z->pc = pop(z); cyc += 6; } break;
        case 1:
            if (q == 0) { uint16_t v = pop(z); if (p == 0) SETBC(v); else if (p == 1) SETDE(v); else if (p == 2) setxy(z, m, v); else { z->a = (uint8_t)(v >> 8); z->f = (uint8_t)v; } }
            else switch (p) {
                case 0: z->pc = pop(z); break;
                case 1: { uint8_t t;
                    t = z->b; z->b = z->b_; z->b_ = t; t = z->c; z->c = z->c_; z->c_ = t;
                    t = z->d; z->d = z->d_; z->d_ = t; t = z->e; z->e = z->e_; z->e_ = t;
                    t = z->h; z->h = z->h_; z->h_ = t; t = z->l; z->l = z->l_; z->l_ = t; } break;
                case 2: z->pc = getxy(z, m); break;
                case 3: z->sp = getxy(z, m); break;
            }
            break;
        case 2: { uint16_t nn = fetch16(z); if (cond(z, y)) z->pc = nn; } break;
        case 3:
            switch (y) {
            case 0: z->pc = fetch16(z); break;
            case 1: return exec_cb(z, m, m ? (int8_t)fetch(z) : 0) + (m ? 0 : 0);
            case 2: { uint8_t n = fetch(z); z->out(z->ctx, (uint16_t)(z->a << 8 | n), z->a); } break;
            case 3: { uint8_t n = fetch(z); z->a = z->in(z->ctx, (uint16_t)(z->a << 8 | n)); } break;
            case 4: { uint16_t t = rd16(z, z->sp); wr16(z, z->sp, getxy(z, m)); setxy(z, m, t); } break;
            case 5: { uint16_t t = DE; SETDE(HL); SETHL(t); } break;
            case 6: z->iff1 = z->iff2 = 0; break;
            case 7: z->iff1 = z->iff2 = 1; z->ei_delay = 1; break;
            }
            break;
        case 4: { uint16_t nn = fetch16(z); if (cond(z, y)) { push(z, z->pc); z->pc = nn; cyc += 7; } } break;
        case 5:
            if (q == 0) { uint16_t v = p == 0 ? BC : p == 1 ? DE : p == 2 ? getxy(z, m) : (uint16_t)(z->a << 8 | z->f); push(z, v); }
            else if (p == 0) { uint16_t nn = fetch16(z); push(z, z->pc); z->pc = nn; }
            /* DD, ED, FD prefixes are handled by the caller */
            break;
        case 6: alu(z, y, fetch(z)); break;
        case 7: push(z, z->pc); z->pc = (uint16_t)(y * 8); break;
        }
        break;
    }
    (void)d;
    return cyc;
}

void z80_reset(Z80 *z) {
    if (!tables_ready) init_tables();
    z->pc = 0; z->sp = 0xffff; z->a = z->f = 0xff; z->i = z->r = 0; z->iff1 = z->iff2 = 0; z->im = 0; z->halted = 0;
    z->ix = z->iy = 0xffff; z->ei_delay = 0; z->nmi_pending = 0;
}

int z80_step(Z80 *z) {
    if (z->nmi_pending) {
        z->nmi_pending = 0; if (z->halted) { z->halted = 0; z->pc++; }
        z->iff2 = z->iff1; z->iff1 = 0; push(z, z->pc); z->pc = 0x66; z->cycles += 11; return 11;
    }
    if (z->irq_line && z->iff1 && !z->ei_delay) {
        if (z->halted) { z->halted = 0; z->pc++; }
        z->iff1 = z->iff2 = 0; push(z, z->pc);
        if (z->im == 2) { z->pc = rd16(z, (uint16_t)(z->i << 8 | 0xff)); z->cycles += 19; return 19; }
        z->pc = 0x38; z->cycles += 13; return 13;
    }
    z->ei_delay = 0;
    uint8_t op = fetch(z);
    z->r = (uint8_t)((z->r & 0x80) | ((z->r + 1) & 0x7f));
    int m = 0, c = 0;
    while (op == 0xdd || op == 0xfd) {           /* index prefixes (the last one counts) */
        m = op == 0xdd ? 1 : 2; c += 0; op = fetch(z);
        z->r = (uint8_t)((z->r & 0x80) | ((z->r + 1) & 0x7f));
    }
    if (op == 0xed) c += exec_ed(z) + (m ? 4 : 0);
    else if (op == 0xcb) c += m ? exec_cb(z, m, (int8_t)fetch(z)) : exec_cb(z, 0, 0);
    else c += exec(z, op, m);
    z->cycles += c;
    return c;
}

void z80_run(Z80 *z, long cycles) {
    long end = z->cycles + cycles;
    while (z->cycles < end) z80_step(z);
}

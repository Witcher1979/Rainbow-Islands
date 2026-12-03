/* 68000 interpreter fallback: runs code that has no static translation (and RAM trampolines).
   Port of tools/cpu68k.py – identical semantics and cycle model, so results stay byte-identical with the
   reference emulator whether an instruction is translated or interpreted. */
#include "m68k_rt.h"
#include "whdload.h"

int rt_is_translated(uint32_t pc);          /* generated */

static uint32_t ipc;
uint64_t INTERP_COUNT;              /* instructions run by the interpreter (diagnostic) */                        /* fetch pointer during one instruction */
static uint32_t fw(void) { uint32_t v = bus_rw(ipc); ipc += 2; return v; }
static uint32_t fl(void) { uint32_t v = bus_rl(ipc); ipc += 4; return v; }

static uint32_t idx_ea(uint32_t base) {
    uint32_t e = fw(); int r = (e >> 12) & 7;
    uint32_t v = (e & 0x8000) ? A[r] : D[r];
    if (!(e & 0x800)) v = (uint32_t)sx16(v & 0xffff);
    return base + v + (uint32_t)sx8(e & 0xff);
}
static uint32_t ea_addr(int mode, int reg, int sz) {
    switch (mode) {
    case 2: return A[reg];
    case 3: { uint32_t a = A[reg]; A[reg] += (reg == 7 && sz == 1) ? 2 : sz; return a; }
    case 4: A[reg] -= (reg == 7 && sz == 1) ? 2 : sz; return A[reg];
    case 5: { uint32_t b = A[reg]; return b + (uint32_t)sx16(fw()); }
    case 6: return idx_ea(A[reg]);
    }
    switch (reg) {
    case 0: return (uint32_t)sx16(fw());
    case 1: return fl();
    case 2: { uint32_t p = ipc; return p + (uint32_t)sx16(fw()); }
    case 3: return idx_ea(ipc);
    }
    rt_fatal("bad effective address (interpreter)", PCS);
    return 0;
}
static uint32_t read_ea(int mode, int reg, int sz) {
    if (mode == 0) return D[reg] & MASK(sz);
    if (mode == 1) return A[reg] & MASK(sz);
    if (mode == 7 && reg == 4) return sz == 1 ? (fw() & 0xff) : sz == 2 ? fw() : fl();
    return rdsz(ea_addr(mode, reg, sz), sz);
}
typedef struct { int kind; uint32_t v; } Loc;    /* kind 0 = Dn, 1 = An, 2 = memory */
static Loc loc(int mode, int reg, int sz) {
    Loc l;
    if (mode == 0) { l.kind = 0; l.v = (uint32_t)reg; }
    else if (mode == 1) { l.kind = 1; l.v = (uint32_t)reg; }
    else { l.kind = 2; l.v = ea_addr(mode, reg, sz); }
    return l;
}
static uint32_t rloc(Loc l, int sz) { return l.kind == 0 ? D[l.v] & MASK(sz) : l.kind == 1 ? A[l.v] & MASK(sz) : rdsz(l.v, sz); }
static void wloc(Loc l, int sz, uint32_t v) { if (l.kind == 0) setd((int)l.v, sz, v); else if (l.kind == 1) A[l.v] = v; else wrsz(l.v, sz, v); }

static const int SZC[3] = {1, 2, 4};

static int JUMPED;                          /* set when an instruction changes control flow */
static void setpc(uint32_t a) { PC = a; JUMPED = 1; }
static void exc(int vec, uint32_t pc) { exception(vec, pc); JUMPED = 1; }
static int priv(void) { if (!SF) { exc(8, PCS); return 0; } return 1; }

static void g0(int op, int mode, int reg, int rx) {
    if ((op & 0x100) || rx == 4) {
        if ((op & 0x100) && mode == 1) {                 /* MOVEP */
            uint32_t a = A[reg] + (uint32_t)sx16(fw()); int n = (op & 0x40) ? 4 : 2;
            if (op & 0x80) { for (int i = 0; i < n; i++) bus_wb(a + 2 * i, (uint8_t)(D[rx] >> (8 * (n - 1 - i)))); }
            else { uint32_t v = 0; for (int i = 0; i < n; i++) v = (v << 8) | bus_rb(a + 2 * i); setd(rx, n, v); }
            return;
        }
        uint32_t bit = (op & 0x100) ? D[rx] : (fw() & 0xff); int kind = (op >> 6) & 3;
        if (mode == 0) {
            bit &= 31; uint32_t v = D[reg]; ZF = !(v & (1u << bit));
            if (kind == 1) v ^= 1u << bit; else if (kind == 2) v &= ~(1u << bit); else if (kind == 3) v |= 1u << bit;
            D[reg] = v; return;
        }
        bit &= 7;
        if (mode == 7 && reg == 4) { uint32_t v = fw() & 0xff; ZF = !(v & (1u << bit)); return; }
        uint32_t a = ea_addr(mode, reg, 1), v = bus_rb(a); ZF = !(v & (1u << bit));
        if (kind) { if (kind == 1) v ^= 1u << bit; else if (kind == 2) v &= ~(1u << bit); else v |= 1u << bit; bus_wb(a, (uint8_t)v); }
        return;
    }
    int szb = (op >> 6) & 3;
    if (szb == 3) rt_fatal("bad group-0 opcode (interpreter)", PCS);
    int sz = SZC[szb];
    uint32_t im = sz == 1 ? (fw() & 0xff) : sz == 2 ? fw() : fl();
    if (mode == 7 && reg == 4) {
        if (sz == 1) { uint32_t c = get_ccr(); c = rx == 0 ? (c | im) : rx == 1 ? (c & im) : (c ^ im); set_ccr(c); }
        else { if (!priv()) return; uint32_t s = get_sr(); s = rx == 0 ? (s | im) : rx == 1 ? (s & im) : (s ^ im); set_sr(s); }
        return;
    }
    Loc l = loc(mode, reg, sz); uint32_t d = rloc(l, sz), r;
    switch (rx) {
    case 0: r = d | im; f_logic(r, sz); wloc(l, sz, r); break;
    case 1: r = d & im; f_logic(r, sz); wloc(l, sz, r); break;
    case 2: wloc(l, sz, op_sub(im, d, sz, 0, 0, 1)); break;
    case 3: wloc(l, sz, op_add(im, d, sz, 0, 0)); break;
    case 5: r = d ^ im; f_logic(r, sz); wloc(l, sz, r); break;
    case 6: op_sub(im, d, sz, 0, 0, 0); break;
    default: rt_fatal("bad group-0 opcode (interpreter)", PCS);
    }
}

static void movem(int op, int mode, int reg) {
    int sz = (op & 0x40) ? 4 : 2; uint32_t mask = fw(); int n = 0;
    for (int i = 0; i < 16; i++) if (mask & (1u << i)) n++;
    if (op & 0x400) {
        uint32_t a = mode == 3 ? A[reg] : ea_addr(mode, reg, sz);
        for (int i = 0; i < 16; i++) if (mask & (1u << i)) {
            uint32_t v = rdsz(a, sz); if (sz == 2) v = (uint32_t)sx16(v);
            if (i < 8) D[i] = v; else A[i - 8] = v;
            a += sz;
        }
        if (mode == 3) A[reg] = a;
    } else if (mode == 4) {
        uint32_t a = A[reg];
        for (int i = 0; i < 16; i++) if (mask & (1u << i)) { int k = 15 - i; a -= sz; wrsz(a, sz, k < 8 ? D[k] : A[k - 8]); }
        A[reg] = a;
    } else {
        uint32_t a = ea_addr(mode, reg, sz);
        for (int i = 0; i < 16; i++) if (mask & (1u << i)) { wrsz(a, sz, i < 8 ? D[i] : A[i - 8]); a += sz; }
    }
    CYCLES += 4 * n;
}

static void g4(int op, int mode, int reg, int rx) {
    if (op == 0x4e75) { setpc(pop32()); return; }
    if (op == 0x4e73) { if (!priv()) return; uint32_t sr = pop16(); setpc(pop32()); set_sr(sr); return; }
    if (op == 0x4e77) { set_ccr(pop16()); setpc(pop32()); return; }
    if (op == 0x4e71) return;
    if (op == 0x4e70) { if (!priv()) return; CYCLES += 128; return; }
    if (op == 0x4e76) { if (VF) exc(7, ipc); return; }
    if (op == 0x4e72) { if (!priv()) return; uint32_t v = fw(); set_sr(v); STOPPED = 1; setpc(ipc); return; }
    if (op == 0x4afc) { exc(4, PCS); return; }
    if ((op & 0xfff0) == 0x4e40) { exc(32 + (op & 15), ipc); return; }
    if ((op & 0xfff8) == 0x4e50) { int32_t d = sx16(fw()); push32(A[reg]); A[reg] = A[7]; A[7] += (uint32_t)d; return; }
    if ((op & 0xfff8) == 0x4e58) { A[7] = A[reg]; A[reg] = pop32(); return; }
    if ((op & 0xfff0) == 0x4e60) { if (!priv()) return; if (op & 8) A[reg] = USP; else USP = A[reg]; return; }
    if ((op & 0xffc0) == 0x4e80) { uint32_t a = ea_addr(mode, reg, 4); push32(ipc); setpc(a); return; }
    if ((op & 0xffc0) == 0x4ec0) { setpc(ea_addr(mode, reg, 4)); return; }
    if ((op & 0x1c0) == 0x1c0) { A[rx] = ea_addr(mode, reg, 4); return; }
    if ((op & 0x1c0) == 0x180) {
        int32_t v = sx16(read_ea(mode, reg, 2)), dv = sx16(D[rx] & 0xffff);
        if (dv < 0) { NF = 1; exc(6, ipc); } else if (dv > v) { NF = 0; exc(6, ipc); }
        return;
    }
    if ((op & 0xfff8) == 0x4840) { uint32_t v = (D[reg] << 16) | (D[reg] >> 16); D[reg] = v; f_logic(v, 4); return; }
    if ((op & 0xffc0) == 0x4840) { uint32_t a = ea_addr(mode, reg, 4); A[7] -= 4; wr32(A[7], a); return; }
    if ((op & 0xfff8) == 0x4880) { uint32_t v = (uint32_t)sx8(D[reg]) & 0xffff; setd(reg, 2, v); f_logic(v, 2); return; }
    if ((op & 0xfff8) == 0x48c0) { uint32_t v = (uint32_t)sx16(D[reg]); D[reg] = v; f_logic(v, 4); return; }
    if ((op & 0xfb80) == 0x4880) { movem(op, mode, reg); return; }
    if ((op & 0xffc0) == 0x4800) { Loc l = loc(mode, reg, 1); uint32_t v = rloc(l, 1); wloc(l, 1, bcd_sub(v, 0)); return; }
    if ((op & 0xffc0) == 0x40c0) { Loc l = loc(mode, reg, 2); wloc(l, 2, get_sr()); return; }
    if ((op & 0xffc0) == 0x44c0) { set_ccr(read_ea(mode, reg, 2)); return; }
    if ((op & 0xffc0) == 0x46c0) { if (!priv()) return; set_sr(read_ea(mode, reg, 2)); return; }
    if ((op & 0xffc0) == 0x4ac0) { Loc l = loc(mode, reg, 1); uint32_t v = rloc(l, 1); f_logic(v, 1); wloc(l, 1, v | 0x80); return; }
    int szb = (op >> 6) & 3;
    if (szb != 3) {
        int sz = SZC[szb], k = op >> 8;
        if (k == 0x4a) { f_logic(read_ea(mode, reg, sz), sz); return; }
        if (k == 0x42 || k == 0x44 || k == 0x40 || k == 0x46) {
            Loc l = loc(mode, reg, sz);
            if (k == 0x42) { if (l.kind == 2) (void)rdsz(l.v, sz); wloc(l, sz, 0); f_logic(0, sz); return; }
            uint32_t v = rloc(l, sz);
            if (k == 0x44) wloc(l, sz, op_sub(v, 0, sz, 0, 0, 1));
            else if (k == 0x40) wloc(l, sz, op_sub(v, 0, sz, XF, 1, 1));
            else { uint32_t r = ~v & MASK(sz); f_logic(r, sz); wloc(l, sz, r); }
            return;
        }
    }
    rt_fatal("unimplemented opcode (interpreter)", PCS);
}

static void g5(int op, int mode, int reg, int rx) {
    int szb = (op >> 6) & 3;
    if (szb == 3) {
        int c = (op >> 8) & 15;
        if (mode == 1) {
            uint32_t base = ipc; int32_t d = sx16(fw());
            if (!cc(c)) { uint32_t v = (D[reg] - 1) & 0xffff; setd(reg, 2, v); if (v != 0xffff) setpc(base + (uint32_t)d); }
            return;
        }
        Loc l = loc(mode, reg, 1); wloc(l, 1, cc(c) ? 0xff : 0); return;
    }
    int sz = SZC[szb], q = rx ? rx : 8;
    if (mode == 1) { A[reg] += (op & 0x100) ? (uint32_t)-q : (uint32_t)q; return; }
    Loc l = loc(mode, reg, sz); uint32_t v = rloc(l, sz);
    wloc(l, sz, (op & 0x100) ? op_sub((uint32_t)q, v, sz, 0, 0, 1) : op_add((uint32_t)q, v, sz, 0, 0));
}

static void arith(int op, int hi, int mode, int reg, int rx) {
    int opm = (op >> 6) & 7;
    if ((hi == 9 || hi == 0xb || hi == 0xd) && (opm == 3 || opm == 7)) {
        int sz = opm == 3 ? 2 : 4; uint32_t s = read_ea(mode, reg, sz); if (sz == 2) s = (uint32_t)sx16(s);
        if (hi == 0xd) A[rx] += s; else if (hi == 9) A[rx] -= s; else op_sub(s, A[rx], 4, 0, 0, 0);
        return;
    }
    if ((hi == 8 || hi == 0xc) && (opm == 3 || opm == 7)) {
        uint32_t s = read_ea(mode, reg, 2);
        if (hi == 0xc) {
            uint32_t r = opm == 3 ? s * (D[rx] & 0xffff) : (uint32_t)(sx16(s) * sx16(D[rx] & 0xffff));
            D[rx] = r; f_logic(r, 4); CYCLES += 66; return;
        }
        CYCLES += 136;
        if (s == 0) { exc(5, ipc); return; }
        if (opm == 3) {
            uint32_t q = D[rx] / s, rem = D[rx] % s;
            if (q > 0xffff) { VF = 1; CF = 0; return; }
            D[rx] = ((rem & 0xffff) << 16) | (q & 0xffff); f_logic(q & 0xffff, 2);
        } else {
            int64_t dv = (int32_t)D[rx], s2 = sx16(s), q = (dv < 0 ? -dv : dv) / (s2 < 0 ? -s2 : s2);
            if ((dv < 0) != (s2 < 0)) q = -q;
            int64_t rem = dv - q * s2;
            if (q < -0x8000 || q > 0x7fff) { VF = 1; CF = 0; return; }
            D[rx] = (((uint32_t)rem & 0xffff) << 16) | ((uint32_t)q & 0xffff); f_logic((uint32_t)q & 0xffff, 2);
        }
        return;
    }
    int sz = SZC[opm & 3];
    if (opm >= 4 && (mode == 0 || mode == 1)) {
        if (hi == 0xb && mode == 1) { uint32_t s = rdsz(ea_addr(3, reg, sz), sz), d = rdsz(ea_addr(3, rx, sz), sz); op_sub(s, d, sz, 0, 0, 0); return; }
        if (hi == 0xc && (opm == 5 || opm == 6)) {
            if (opm == 5 && mode == 0) { uint32_t t = D[rx]; D[rx] = D[reg]; D[reg] = t; return; }
            if (opm == 5) { uint32_t t = A[rx]; A[rx] = A[reg]; A[reg] = t; return; }
            if (mode == 1) { uint32_t t = D[rx]; D[rx] = A[reg]; A[reg] = t; return; }
        }
        if ((hi == 8 || hi == 0xc) && opm == 4) {
            if (mode) { uint32_t s = bus_rb(ea_addr(4, reg, 1)), a = ea_addr(4, rx, 1), d = bus_rb(a); bus_wb(a, (uint8_t)(hi == 8 ? bcd_sub(s, d) : bcd_add(s, d))); }
            else { uint32_t s = D[reg] & 0xff, d = D[rx] & 0xff; setd(rx, 1, hi == 8 ? bcd_sub(s, d) : bcd_add(s, d)); }
            return;
        }
        if (hi == 9 || hi == 0xd) {
            if (mode) {
                uint32_t s = rdsz(ea_addr(4, reg, sz), sz), a = ea_addr(4, rx, sz), d = rdsz(a, sz);
                wrsz(a, sz, hi == 9 ? op_sub(s, d, sz, XF, 1, 1) : op_add(s, d, sz, XF, 1));
            } else {
                uint32_t s = D[reg] & MASK(sz), d = D[rx] & MASK(sz);
                setd(rx, sz, hi == 9 ? op_sub(s, d, sz, XF, 1, 1) : op_add(s, d, sz, XF, 1));
            }
            return;
        }
    }
    if (hi == 0xb && opm >= 4) { Loc l = loc(mode, reg, sz); uint32_t r = rloc(l, sz) ^ (D[rx] & MASK(sz)); f_logic(r, sz); wloc(l, sz, r); return; }
    if (hi == 0xb) { uint32_t s = read_ea(mode, reg, sz); op_sub(s, D[rx] & MASK(sz), sz, 0, 0, 0); return; }
    Loc l; uint32_t s, d;
    if (opm >= 4) { l = loc(mode, reg, sz); d = rloc(l, sz); s = D[rx] & MASK(sz); }
    else { s = read_ea(mode, reg, sz); d = D[rx] & MASK(sz); l.kind = 0; l.v = (uint32_t)rx; }
    uint32_t r;
    if (hi == 8) { r = s | d; f_logic(r, sz); }
    else if (hi == 0xc) { r = s & d; f_logic(r, sz); }
    else if (hi == 0xd) r = op_add(s, d, sz, 0, 0);
    else r = op_sub(s, d, sz, 0, 0, 1);
    wloc(l, sz, r);
}

static void shift(int op, int mode, int reg, int rx) {
    int szb = (op >> 6) & 3, left = (op >> 8) & 1;
    if (szb == 3) { int kind = (op >> 9) & 3; Loc l = loc(mode, reg, 2); uint32_t v = rloc(l, 2); wloc(l, 2, do_shift(kind, left, v, 1, 2)); return; }
    int sz = SZC[szb], kind = (op >> 3) & 3;
    int cnt = (op & 0x20) ? (int)(D[rx] & 63) : (rx ? rx : 8);
    uint32_t v = D[reg] & MASK(sz);
    CYCLES += 2 * cnt;
    setd(reg, sz, do_shift(kind, left, v, cnt, sz));
}

/* execute one instruction at PC (accounting already done by the caller) */
static void exec1(void) {
    ipc = PC; JUMPED = 0;
    int op = (int)fw();
    int hi = op >> 12, mode = (op >> 3) & 7, reg = op & 7, rx = (op >> 9) & 7;
    switch (hi) {
    case 0: g0(op, mode, reg, rx); break;
    case 1: case 2: case 3: {
        int sz = hi == 1 ? 1 : hi == 3 ? 2 : 4;
        uint32_t v = read_ea(mode, reg, sz); int dm = (op >> 6) & 7;
        if (dm == 1) { A[rx] = sz == 2 ? (uint32_t)sx16(v) : v; break; }
        Loc l = loc(dm, rx, sz); wloc(l, sz, v); f_logic(v, sz); break;
    }
    case 4: g4(op, mode, reg, rx); break;
    case 5: g5(op, mode, reg, rx); break;
    case 6: {
        int c = (op >> 8) & 15; int32_t d = op & 0xff; uint32_t base = ipc;
        if (d == 0) d = sx16(fw()); else if (d & 0x80) d -= 0x100;
        uint32_t tgt = base + (uint32_t)d;
        if (c == 1) { push32(ipc); setpc(tgt); }
        else if (cc(c)) setpc(tgt);
        break;
    }
    case 7: { if (op & 0x100) rt_fatal("bad moveq", PCS); uint32_t v = (uint32_t)sx8(op & 0xff); D[rx] = v; f_logic(v, 4); break; }
    case 8: case 9: case 0xb: case 0xc: case 0xd: arith(op, hi, mode, reg, rx); break;
    case 0xe: shift(op, mode, reg, rx); break;
    case 0xa: exc(10, PCS); break;
    default: exc(11, PCS); break;
    }
    if (!JUMPED) PC = ipc;
}

/* Run untranslated code until execution reaches a translated address.
   returns 0 = continue in translated code (PC set), 2 = frame limit reached (leave cpu_run). */
int rt_interpret(void) {
    for (;;) {
        if (STOPPED) return 0;                       /* the dispatcher handles the stopped state */
        if (rt_is_translated(PC)) return 0;
        uint32_t a = PC;
        if (BATCH >= RT_BATCH) { int r = rt_end_batch(); BATCH = 0; if (r == 2) return 2; if (r == 1) continue; }
        BATCH++;
        if (a >= IMG_BASE && a < IMG_END) EXECUTED[a - IMG_BASE] = 1;
        PCS = a;
        if (a - WHD_RESLOAD < 0x100u) { whd_resload(a - WHD_RESLOAD); PC = pop32(); if (WHD_ABORTED) return 2; continue; }
        { static long tr = -1; if (tr < 0) tr = getenv("RI_TRACE") ? atol(getenv("RI_TRACE")) : 0; if (tr > 0) { tr--; fprintf(stderr, "T %06x %04x  d0=%x d1=%x a0=%x a7=%x\n", a, rd16(a), D[0], D[1], A[0], A[7]); } }
        CYCLES += 4; ICOUNT++;
        exec1();
        INTERP_COUNT++;
    }
}

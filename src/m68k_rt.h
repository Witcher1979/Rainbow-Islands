/* Rainbow Islands native runtime: 68000 state and instruction semantics used by translated code.
   Semantics mirror tools/cpu68k.py exactly (flags, cycle model), so native runs can be checked
   byte-for-byte against the Python reference emulator. */
#ifndef M68K_RT_H
#define M68K_RT_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHIP 0x80000u

extern uint32_t D[8], A[8], PC, USP, SSP;
extern int XF, NF, ZF, VF, CF, SF, TF, IPL, STOPPED;
extern uint64_t CYCLES, ICOUNT;
extern uint32_t PCS;                 /* address of instruction being executed */
extern uint8_t MEM[CHIP];

/* bus (amiga.c) */
uint32_t bus_rb(uint32_t a);
uint32_t bus_rw(uint32_t a);
uint32_t bus_rl(uint32_t a);
void bus_wb(uint32_t a, uint8_t v);
void bus_ww(uint32_t a, uint16_t v);
void bus_wl(uint32_t a, uint32_t v);
void rt_fatal(const char *msg, uint32_t a);

static inline uint32_t rd8(uint32_t a)  { a &= 0xffffff; return a < CHIP ? MEM[a] : bus_rb(a); }
static inline uint32_t rd16(uint32_t a) {
    if (a & 1) rt_fatal("address error (word read)", a);
    a &= 0xffffff; return a < CHIP - 1 ? (uint32_t)(MEM[a] << 8 | MEM[a + 1]) : bus_rw(a);
}
static inline uint32_t rd32(uint32_t a) {
    if (a & 1) rt_fatal("address error (long read)", a);
    a &= 0xffffff;
    return a < CHIP - 3 ? ((uint32_t)MEM[a] << 24 | MEM[a + 1] << 16 | MEM[a + 2] << 8 | MEM[a + 3]) : bus_rl(a);
}
#ifdef RI_WATCH
extern uint32_t WATCH_LO, WATCH_HI; void watch_hit(uint32_t a, uint32_t v, int sz);
#define WATCH(a, v, sz) do { if ((a) < WATCH_HI && (a) + (sz) > WATCH_LO) watch_hit(a, v, sz); } while (0)
#else
#define WATCH(a, v, sz) do { } while (0)
#endif
static inline void wr8(uint32_t a, uint32_t v)  { WATCH(a & 0xffffff, v, 1); a &= 0xffffff; if (a < CHIP) MEM[a] = (uint8_t)v; else bus_wb(a, (uint8_t)v); }
static inline void wr16(uint32_t a, uint32_t v) {
    if (a & 1) rt_fatal("address error (word write)", a);
    a &= 0xffffff; v &= 0xffff; WATCH(a, v, 2);
    if (a < CHIP - 1) { MEM[a] = (uint8_t)(v >> 8); MEM[a + 1] = (uint8_t)v; } else bus_ww(a, (uint16_t)v);
}
static inline void wr32(uint32_t a, uint32_t v) {
    if (a & 1) rt_fatal("address error (long write)", a);
    a &= 0xffffff; WATCH(a, v, 4);
    if (a < CHIP - 3) { MEM[a] = v >> 24; MEM[a + 1] = (uint8_t)(v >> 16); MEM[a + 2] = (uint8_t)(v >> 8); MEM[a + 3] = (uint8_t)v; }
    else bus_wl(a, v);
}
static inline uint32_t rdsz(uint32_t a, int sz) { return sz == 1 ? rd8(a) : sz == 2 ? rd16(a) : rd32(a); }
static inline void wrsz(uint32_t a, int sz, uint32_t v) { if (sz == 1) wr8(a, v); else if (sz == 2) wr16(a, v); else wr32(a, v); }

#define MASK(sz) ((sz) == 1 ? 0xffu : (sz) == 2 ? 0xffffu : 0xffffffffu)
#define MSB(sz)  ((sz) == 1 ? 0x80u : (sz) == 2 ? 0x8000u : 0x80000000u)
static inline int32_t sx16(uint32_t v) { return (int16_t)(uint16_t)v; }
static inline int32_t sx8(uint32_t v)  { return (int8_t)(uint8_t)v; }
static inline int32_t sxsz(uint32_t v, int sz) { return sz == 1 ? sx8(v) : sz == 2 ? sx16(v) : (int32_t)v; }

static inline void push32(uint32_t v) { A[7] -= 4; wr32(A[7], v); }
static inline void push16(uint32_t v) { A[7] -= 2; wr16(A[7], v); }
static inline uint32_t pop32(void) { uint32_t v = rd32(A[7]); A[7] += 4; return v; }
static inline uint32_t pop16(void) { uint32_t v = rd16(A[7]); A[7] += 2; return v; }

static inline void setd(int n, int sz, uint32_t v) { uint32_t m = MASK(sz); D[n] = (D[n] & ~m) | (v & m); }

static inline void f_nz(uint32_t r, int sz) { NF = (r & MSB(sz)) != 0; ZF = (r & MASK(sz)) == 0; }
static inline void f_logic(uint32_t r, int sz) { f_nz(r, sz); VF = CF = 0; }

static inline uint32_t op_add(uint32_t s, uint32_t d, int sz, int x, int keepz) {
    uint64_t m = MASK(sz), full = (uint64_t)s + d + x; uint32_t r = (uint32_t)(full & m);
    CF = XF = full > m; VF = ((s ^ r) & (d ^ r) & MSB(sz)) != 0; NF = (r & MSB(sz)) != 0;
    if (keepz) { if (r) ZF = 0; } else ZF = r == 0;
    return r;
}
static inline uint32_t op_sub(uint32_t s, uint32_t d, int sz, int x, int keepz, int setx) {
    int64_t full = (int64_t)d - s - x; uint32_t r = (uint32_t)((uint64_t)full & MASK(sz));
    int c = full < 0; CF = c; if (setx) XF = c;
    VF = ((s ^ d) & (r ^ d) & MSB(sz)) != 0; NF = (r & MSB(sz)) != 0;
    if (keepz) { if (r) ZF = 0; } else ZF = r == 0;
    return r;
}
static inline int cc(int c) {
    switch (c) {
    case 0: return 1; case 1: return 0; case 2: return !CF && !ZF; case 3: return CF || ZF;
    case 4: return !CF; case 5: return CF; case 6: return !ZF; case 7: return ZF;
    case 8: return !VF; case 9: return VF; case 10: return !NF; case 11: return NF;
    case 12: return NF == VF; case 13: return NF != VF; case 14: return !ZF && NF == VF;
    default: return ZF || NF != VF;
    }
}
static inline uint32_t get_ccr(void) { return XF << 4 | NF << 3 | ZF << 2 | VF << 1 | CF; }
static inline uint32_t get_sr(void) { return TF << 15 | SF << 13 | IPL << 8 | get_ccr(); }
static inline void set_ccr(uint32_t v) { XF = v >> 4 & 1; NF = v >> 3 & 1; ZF = v >> 2 & 1; VF = v >> 1 & 1; CF = v & 1; }
static inline void set_sr(uint32_t v) {
    int ns = v >> 13 & 1;
    if (ns != SF) { if (ns) { USP = A[7]; A[7] = SSP; } else { SSP = A[7]; A[7] = USP; } }
    SF = ns; TF = v >> 15 & 1; IPL = v >> 8 & 7; set_ccr(v);
}
/* exception: push pc (given) and sr, jump through vector. Caller does "goto dispatch". */
static inline void exception(int vec, uint32_t pc) {
    uint32_t sr = get_sr();
    if (!SF) { USP = A[7]; A[7] = SSP; SF = 1; }
    TF = 0; push32(pc); push16(sr); PC = bus_rl(vec * 4); CYCLES += 34;
}

static inline uint32_t bcd_add(uint32_t s, uint32_t d) {
    int lo = (s & 15) + (d & 15) + XF, hi = (s >> 4) + (d >> 4), c = 0;
    if (lo > 9) { lo -= 10; hi += 1; }
    if (hi > 9) { hi -= 10; c = 1; }
    uint32_t r = ((hi << 4) | lo) & 0xff; CF = XF = c; if (r) ZF = 0; return r;
}
static inline uint32_t bcd_sub(uint32_t s, uint32_t d) {
    int lo = (d & 15) - (s & 15) - XF, hi = (d >> 4) - (s >> 4), c = 0;
    if (lo < 0) { lo += 10; hi -= 1; }
    if (hi < 0) { hi += 10; c = 1; }
    uint32_t r = ((hi << 4) | lo) & 0xff; CF = XF = c; if (r) ZF = 0; return r;
}
/* shifts: kind 0 AS, 1 LS, 2 ROX, 3 RO */
static inline uint32_t do_shift(int kind, int left, uint32_t v, int cnt, int sz) {
    uint32_t m = MASK(sz), msb = MSB(sz); int bits = sz * 8, V = 0;
    if (cnt == 0) { VF = 0; CF = kind == 2 ? XF : 0; f_nz(v, sz); return v; }
    if (kind == 0) {
        if (left) for (int i = 0; i < cnt; i++) { int c = (v & msb) != 0; uint32_t nv = (v << 1) & m; if ((nv & msb) != (v & msb)) V = 1; v = nv; CF = XF = c; }
        else for (int i = 0; i < cnt; i++) { int c = v & 1; v = (v >> 1) | (v & msb); CF = XF = c; }
    } else if (kind == 1) {
        if (left) for (int i = 0; i < cnt; i++) { int c = (v & msb) != 0; v = (v << 1) & m; CF = XF = c; }
        else for (int i = 0; i < cnt; i++) { int c = v & 1; v >>= 1; CF = XF = c; }
    } else if (kind == 2) {
        for (int i = 0; i < cnt; i++) {
            int c;
            if (left) { c = (v & msb) != 0; v = ((v << 1) | XF) & m; }
            else { c = v & 1; v = (v >> 1) | (XF ? msb : 0); }
            XF = c;
        }
        CF = XF;
    } else {
        int n = cnt % bits;
        if (left) { if (n) v = ((v << n) | (v >> (bits - n))) & m; CF = v & 1; }
        else { if (n) v = ((v >> n) | (v << (bits - n))) & m; CF = (v & msb) != 0; }
    }
    VF = V; f_nz(v, sz); return v;
}

/* runtime hooks provided by amiga.c */
int  rt_end_batch(void);          /* 0 = continue, 1 = PC changed (interrupt), 2 = stop */
void rt_hle_disk_read(void);
void rt_hle_disk_write(void);
void rt_unknown_pc(uint32_t pc);
extern int BATCH;
extern int RT_BATCH;                /* instructions between hardware/interrupt checks (reference model: 200) */
extern uint8_t *EXECUTED;          /* one byte per image byte */
extern uint32_t IMG_BASE, IMG_END;
extern int OPT_ISLAND, OPT_LIVES;
/* observer called when the game's sound driver reaches $356e (song request, d0), $3586 (song accepted, d0), $36fe (start a sound on a voice,
   a4) or $33f6 (all voices stopped). It only reads state: the game is not changed. */
extern void (*RT_SOUND_HOOK)(uint32_t pc);
void rt_island_hook(void);
int cpu_run(void);                 /* translated code entry (generated) */
int rt_is_translated(uint32_t pc); /* generated */
int rt_interpret(void);            /* interp.c: run untranslated code until a translated address */
extern uint64_t INTERP_COUNT;

#endif

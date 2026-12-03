/* WHDLoad environment for running an installer "slave" unchanged inside the emulator.
   The slave's calls into WHDLoad (resload_* functions) are serviced here in C: disk loading from the
   installed disk images, patch lists, executable relocation, CRC16, settings tags, file load/save.
   Memory map: chip RAM 0-$7FFFF, expansion memory at WHD_EXPMEM, the slave at WHD_SLAVE,
   the resload function table at WHD_RESLOAD (each entry traps into whd_resload()). */
#include "m68k_rt.h"
#include "whdload.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const uint8_t *disks[4]; static size_t disk_len[4];
static const char *data_dir = ".";
static int custom[6];                 /* CUSTOM1..5 values */
int WHD_ABORTED;
int WHD_SKIP_DECRUNCH_PATCH_AT = -1;  /* offset (from patch base) of a patch to leave out, or -1 */

static uint32_t m_rl(uint32_t a) { return (uint32_t)MEM[a] << 24 | MEM[a + 1] << 16 | MEM[a + 2] << 8 | MEM[a + 3]; }
static uint32_t m_rw(uint32_t a) { return (uint32_t)MEM[a] << 8 | MEM[a + 1]; }
static void m_wl(uint32_t a, uint32_t v) { MEM[a] = v >> 24; MEM[a + 1] = (uint8_t)(v >> 16); MEM[a + 2] = (uint8_t)(v >> 8); MEM[a + 3] = (uint8_t)v; }
static void m_ww(uint32_t a, uint32_t v) { MEM[a] = (uint8_t)(v >> 8); MEM[a + 1] = (uint8_t)v; }
static void cstr(uint32_t a, char *out, int n) { int i = 0; while (i < n - 1 && MEM[a + i]) { out[i] = (char)MEM[a + i]; i++; } out[i] = 0; }

void whd_set_disk(int n, const uint8_t *data, size_t len) { if (n >= 1 && n <= 3) { disks[n] = data; disk_len[n] = len; } }
void whd_set_dir(const char *dir) { data_dir = dir; }
void whd_set_custom(int n, int v) { if (n >= 1 && n <= 5) custom[n] = v; }

/* ---- resload_Patch ---- */
static void do_patch(uint32_t pl, uint32_t dest) {
    uint32_t start = pl, p = pl;
    for (int guard = 0; guard < 4096; guard++) {
        uint32_t cmd = m_rw(p); p += 2;
        if (cmd == 0) return;
        int k = cmd & 0x3fff; uint32_t off;
        if (cmd & 0x8000) { off = m_rw(p); p += 2; } else { off = m_rl(p); p += 4; }
        uint32_t a = dest + off;
        int skip = (int)off == WHD_SKIP_DECRUNCH_PATCH_AT;
        switch (k) {
        case 1: if (!skip) m_ww(a, 0x4e75); break;                                         /* R: rts */
        case 2: { uint32_t f = start + (uint32_t)(int16_t)m_rw(p); p += 2; if (!skip) { m_ww(a, 0x4ef9); m_wl(a + 2, f); } break; }   /* P: jmp */
        case 3: { uint32_t f = start + (uint32_t)(int16_t)m_rw(p); p += 2; if (!skip) { m_ww(a, 0x4eb9); m_wl(a + 2, f); } break; }   /* PS: jsr */
        case 4: { int d = (int16_t)m_rw(p); p += 2; if (!skip) { m_ww(a, 0x6000); m_ww(a + 2, (uint32_t)d & 0xffff); } break; } /* S: bra */
        case 5: if (!skip) m_ww(a, 0x4afc); break;                                         /* I: illegal */
        case 6: { uint32_t v = m_rw(p); p += 2; if (!skip) MEM[a] = (uint8_t)v; break; }   /* B */
        case 7: { uint32_t v = m_rw(p); p += 2; if (!skip) m_ww(a, v); break; }            /* W */
        case 8: { uint32_t v = m_rl(p); p += 4; if (!skip) m_wl(a, v); break; }            /* L */
        case 9: { uint32_t f = dest + (uint32_t)(int16_t)m_rw(p); p += 2; if (!skip) m_wl(a, f); break; }   /* A: address in dest */
        case 10: { uint32_t f = start + (uint32_t)(int16_t)m_rw(p); p += 2; if (!skip) m_wl(a, f); break; } /* PA: slave address */
        case 11: { int n = (int16_t)m_rw(p); p += 2; if (!skip) for (int i = 0; i < n; i += 2) m_ww(a + (uint32_t)i, 0x4e71); break; }   /* NOP */
        case 12: { int n = (int16_t)m_rw(p); p += 2; if (!skip) memset(MEM + a, 0, (size_t)n); break; }   /* C */
        case 13: if (!skip) MEM[a] = 0; break;
        case 14: if (!skip) m_ww(a, 0); break;
        case 15: if (!skip) m_wl(a, 0); break;
        case 16: { uint32_t f = start + (uint32_t)(int16_t)m_rw(p); p += 2; int n = (int16_t)m_rw(p); p += 2;   /* PSS: jsr + nops */
                   if (!skip) { m_ww(a, 0x4eb9); m_wl(a + 2, f); for (int i = 0; i < n; i += 2) m_ww(a + 6 + (uint32_t)i, 0x4e71); } break; }
        case 17: { uint32_t nx = start + (uint32_t)(int16_t)m_rw(p); p = nx; start = nx; (void)a; /* NEXT */
                   /* NEXT carries no address of its own in the real format: undo the address read */ break; }
        case 18: { uint32_t v = m_rw(p); p += 2; if (!skip) MEM[a] = (uint8_t)(MEM[a] + v); break; }
        case 19: { uint32_t v = m_rw(p); p += 2; if (!skip) m_ww(a, m_rw(a) + v); break; }
        case 20: { uint32_t v = m_rl(p); p += 4; if (!skip) m_wl(a, m_rl(a) + v); break; }
        case 21: { int n = (int16_t)m_rw(p); p += 2; if (!skip) memcpy(MEM + a, MEM + p, (size_t)n); p += (uint32_t)((n + 1) & ~1); break; }
        default: fprintf(stderr, "whdload: unknown patch command %d at %06x\n", k, p - 2); return;
        }
    }
}

/* ---- resload_Decrunch for "ATN!" (Imploder-family) data: a C port of the unpacking routine, working
   backwards in place exactly like the original (source and destination may be the same buffer) ---- */
static const uint8_t IMP_BASE[4] = {6, 10, 10, 18}, IMP_BITS[12] = {1, 1, 1, 1, 2, 3, 3, 4, 4, 5, 7, 14};
static uint32_t do_decrunch(uint32_t src, uint32_t dst) {
    if (m_rl(src) != 0x41544e21) return 0;                       /* "ATN!" */
    uint32_t out_len = m_rl(src + 4);
    uint32_t a4 = dst + out_len, a3 = src + m_rl(src + 8), a2 = a3, a5 = dst;
    m_wl(src + 8, m_rl(a2)); m_wl(src + 4, m_rl(a2 + 4)); m_wl(src, m_rl(a2 + 8));   /* original first 12 bytes */
    uint32_t d2 = m_rl(a2 + 12); uint32_t d3w = m_rw(a2 + 16); a2 += 18;
    if (!(d3w & 0x8000)) a3--;
    uint8_t tab[28]; memcpy(tab, MEM + a2, 28);
    uint32_t d3 = d3w & 0xff, d4 = 0;
    #define GETBIT(b) do { int c_ = (d3 >> 7) & 1; d3 = (d3 << 1) & 0xff; \
        if (d3) b = c_; else { d3 = MEM[--a3]; b = (d3 >> 7) & 1; d3 = ((d3 << 1) | (uint32_t)c_) & 0xff; } } while (0)
    for (int guard = 0; guard < 0x400000; guard++) {
        while (d2) { MEM[--a4] = MEM[--a3]; d2--; }
        if (!(a5 < a4)) return a3 == src ? out_len : 0;
        int b, d0;
        GETBIT(b);
        if (!b) { d4 = 2; d0 = 0; }
        else { GETBIT(b);
          if (!b) { d4 = 3; d0 = 1; }
          else { GETBIT(b);
            if (!b) { d4 = 4; d0 = 2; }
            else { GETBIT(b);
              if (!b) { d4 = 5; d0 = 3; }
              else { GETBIT(b);
                if (b) { d4 = MEM[--a3]; d0 = 3; }
                else { d4 &= 0xff; for (int k = 0; k < 3; k++) { GETBIT(b); d4 = ((d4 << 1) | (uint32_t)b) & 0xff; } d4 = (d4 + 6) & 0xff; d0 = 3; } } } } }
        int d1 = d0; uint32_t d5 = 0;
        GETBIT(b);
        if (b) { GETBIT(b); if (b) { d5 = IMP_BASE[d0]; d0 += 8; } else { d5 = 2; d0 += 4; } }
        int n = IMP_BITS[d0];
        d2 = 0; while (n--) { GETBIT(b); d2 = ((d2 << 1) | (uint32_t)b) & 0xffff; }
        d2 = (d2 + d5) & 0xffff;
        d5 = 0; int32_t ma = 0; d0 = d1;
        GETBIT(b);
        if (b) { d1 += d1; GETBIT(b);
            if (b) { ma = (int16_t)(tab[8 + d1] << 8 | tab[9 + d1]); d0 += 8; }
            else { ma = (int16_t)(tab[d1] << 8 | tab[d1 + 1]); d0 += 4; } }
        n = tab[16 + d0];
        while (n--) { GETBIT(b); d5 = (d5 << 1) | (uint32_t)b; }
        uint32_t from = (uint32_t)ma + 1 + d5 + a4;
        do { MEM[--a4] = MEM[--from]; d4 = (d4 - 1) & 0xff; } while (d4);
    }
    #undef GETBIT
    return 0;
}

/* ---- resload_Relocate: AmigaDOS executable in place, hunks one after another, 8-byte aligned ---- */
static uint32_t do_relocate(uint32_t exe) {
    static uint8_t copy[0x80000];
    uint32_t p = 0;
    size_t n = 0x80000; memcpy(copy, MEM + exe, n);
    #define CL(x) ((uint32_t)copy[x] << 24 | copy[(x) + 1] << 16 | copy[(x) + 2] << 8 | copy[(x) + 3])
    if (CL(0) != 0x3f3) { fprintf(stderr, "whdload: not an executable\n"); return 0; }
    p = 4; while (CL(p)) p += 4 * (CL(p) + 1); p += 4;           /* resident library names */
    uint32_t nh = CL(p), first = CL(p + 4), last = CL(p + 8); p += 12; (void)nh;
    int cnt = (int)(last - first + 1); if (cnt > 64) return 0;
    uint32_t size[64], base[64], at = exe;
    for (int i = 0; i < cnt; i++) {
        uint32_t s = CL(p); p += 4;
        if ((s >> 30) == 3) p += 4;                               /* extra attribute long */
        size[i] = (s & 0x3fffffff) * 4; base[i] = at; at += (size[i] + 7) & ~7u;
    }
    memset(MEM + exe, 0, at - exe);
    int h = -1;
    while (p < n) {
        uint32_t t = CL(p) & 0x3fffffff; p += 4;
        if (t == 0x3e9 || t == 0x3ea) { uint32_t l = CL(p) * 4; p += 4; h++; memcpy(MEM + base[h], copy + p, l); p += l; }
        else if (t == 0x3eb) { p += 4; h++; }
        else if (t == 0x3ec) {
            for (;;) { uint32_t c = CL(p); p += 4; if (!c) break; uint32_t th = CL(p); p += 4;
                for (uint32_t i = 0; i < c; i++) { uint32_t o = CL(p); p += 4; uint32_t ad = base[h] + o; m_wl(ad, m_rl(ad) + base[th]); } }
        }
        else if (t == 0x3f0) { for (;;) { uint32_t l = CL(p); p += 4; if (!l) break; p += 4 * l + 4; } }
        else if (t == 0x3f1) { uint32_t l = CL(p); p += 4 + 4 * l; }
        else if (t == 0x3f2) { if (h + 1 >= cnt) break; }
        else { fprintf(stderr, "whdload: unknown hunk %x\n", t); break; }
    }
    return at - exe;
}

static uint32_t crc16(uint32_t a, uint32_t len) {
    uint32_t c = 0;
    for (uint32_t i = 0; i < len; i++) { c ^= MEM[a + i]; for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xa001 : c >> 1; }
    return c;
}

static FILE *host_open(uint32_t name, const char *mode) {
    char nm[256], path[1024]; cstr(name, nm, sizeof nm);
    snprintf(path, sizeof path, "%s/%s", data_dir, nm);
    return fopen(path, mode);
}

/* called when the CPU reaches WHD_RESLOAD + off (after a jsr): do the function; caller returns */
void whd_resload(uint32_t off) {
    if (getenv("WHD_LOG")) fprintf(stderr, "resload $%02x d0=%x d1=%x d2=%x a0=%x a1=%x (from %06x)\n", off, D[0], D[1], D[2], A[0], A[1], rd32(A[7]));
    switch (off) {
    case 0x04: fprintf(stderr, "whdload: abort d0=%x d1=%x\n", D[0], D[1]); WHD_ABORTED = 1; break;
    case 0x08: case 0x1c: {                                          /* LoadFile(a0 name, a1 dest) */
        FILE *f = host_open(A[0], "rb"); if (!f) { D[0] = 0; D[1] = 205; break; }
        size_t n = fread(MEM + (A[1] & (RAM_SIZE - 1)), 1, RAM_SIZE - (A[1] & (RAM_SIZE - 1)), f); fclose(f);
        D[0] = (uint32_t)n; D[1] = 0; break; }
    case 0x0c: {                                                     /* SaveFile(d0 size, a0 name, a1 src) */
        FILE *f = host_open(A[0], "wb"); if (f) { fwrite(MEM + A[1], 1, D[0], f); fclose(f); }
        D[0] = f ? 0xffffffff : 0; break; }
    case 0x10: case 0x20: case 0x54: break;                           /* SetCACR, FlushCache, Delay */
    case 0x24: {                                                     /* GetFileSize(a0 name) */
        FILE *f = host_open(A[0], "rb"); if (!f) { D[0] = 0; break; }
        fseek(f, 0, SEEK_END); D[0] = (uint32_t)ftell(f); fclose(f); break; }
    case 0x28: {                                                     /* DiskLoad(d0 offset, d1 size, d2 disk, a0 dest) */
        int dn = (int)D[2]; uint32_t o = D[0], l = D[1], dst = A[0];
        if (dn < 1 || dn > 3 || !disks[dn] || o + l > disk_len[dn]) { fprintf(stderr, "whdload: bad disk load disk %d off %x len %x\n", dn, o, l); D[0] = 0; D[1] = 1; break; }
        memcpy(MEM + dst, disks[dn] + o, l); D[0] = 0xffffffff; D[1] = 0; break; }
    case 0x18: if (A[0] != A[1] && m_rl(A[0]) == 0x41544e21) {
            /* WHDLoad leaves the packed source intact when unpacking elsewhere (games rely on this) */
            uint32_t src = A[0], dst = A[1], n = m_rl(src + 8) + 64, out = m_rl(src + 4);
            static uint8_t keep[0x100000]; if (n > sizeof keep) n = sizeof keep;
            memcpy(keep, MEM + src, n);
            uint32_t got = do_decrunch(src, dst);
            for (uint32_t i = 0; i < n; i++) { uint32_t a = src + i; if (a < dst || a >= dst + out) MEM[a] = keep[i]; }
            D[0] = got; break;
        } else { uint32_t want = m_rl(A[0] + 4), ok = m_rl(A[0]) == 0x41544e21; D[0] = do_decrunch(A[0], A[1]); if (getenv("WHD_LOG") && ok) fprintf(stderr, "  decrunch -> %x (expected %x)\n", D[0], want); break; }
    case 0x30: D[0] = crc16(A[0], D[0]); break;                       /* CRC16(d0 len, a0 addr) */
    case 0x34: {                                                     /* Control(a0 tags) */
        for (uint32_t t = A[0];; t += 8) {
            uint32_t tag = m_rl(t); if (!tag) break;
            uint32_t v = 0;
            if (tag >= 0x88000007 && tag <= 0x8800000b) v = (uint32_t)custom[tag - 0x88000007 + 1];   /* CUSTOM1..5 */
            m_wl(t + 4, v);
        }
        break; }
    case 0x50: D[0] = do_relocate(A[0]); break;                       /* Relocate(a0 exe, a1 tags) */
    case 0x60: D[0] = 0; break;                                       /* SetCPU */
    case 0x64: do_patch(A[0], A[1]); break;                           /* Patch(a0 list, a1 dest) */
    default: fprintf(stderr, "whdload: unsupported resload function $%x (pc %06x)\n", off, PCS); WHD_ABORTED = 1; break;
    }
}

/* put the slave in memory and start it like WHDLoad does */
int whd_boot(const uint8_t *slave_file, size_t len) {
    if (len < 0x40) return 0;
    #define FL(x) ((uint32_t)slave_file[x] << 24 | slave_file[(x) + 1] << 16 | slave_file[(x) + 2] << 8 | slave_file[(x) + 3])
    uint32_t code_longs = FL(0x1c);                                  /* simple one-hunk slave file */
    size_t code = (size_t)code_longs * 4; if (0x20 + code > len) return 0;
    memset(MEM + WHD_SLAVE, 0, 0x10000);
    memcpy(MEM + WHD_SLAVE, slave_file + 0x20, code);
    if (memcmp(MEM + WHD_SLAVE + 4, "WHDLOADS", 8)) return 0;
    m_wl(WHD_SLAVE + 0x20, WHD_EXPMEM);                               /* ws_ExpMem: where expansion memory is */
    for (uint32_t o = 0; o < 0x100; o += 2) m_ww(WHD_RESLOAD + o, 0x4e75);
    uint32_t loader = m_rw(WHD_SLAVE + 24);
    PC = WHD_SLAVE + loader; A[0] = WHD_RESLOAD; SF = 1; IPL = 0;   /* like WHDLoad: SR=$2000, interrupts off in INTENA */
    A[7] = SSP = WHD_SLAVE - 0x100; USP = 0x7f000;
    WHD_ABORTED = 0;
    return 1;
}

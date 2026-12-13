/* The arcade Rainbow Islands sound board (see arcade.h). */
#include "arcade.h"
#include "z80.h"
#include "ym2151.h"
#include "hdpack.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define CLOCK 4000000.0
static uint8_t rom[0x10000], ram[0x1000];
static int loaded, bank;
static Z80 z;
static YM2151 ym;
/* PC060HA command latch */
static uint8_t slavedata[4], masterdata[4], status, submode, mainmode;
static int nmi_enabled, nmi_req;
static long keyons; static uint32_t keych;
long ARCADE_YM_WRITES[256];        /* writes per YM2151 register (for probing) */
void (*ARCADE_KEYON_HOOK)(int ch, int kc, int kf, long cycles);   /* analysis: every key-on */

static void update_nmi(void) { if (nmi_enabled && nmi_req) { z.nmi_pending = 1; nmi_req = 0; } }

static uint8_t mem_rd(void *c, uint16_t a) {
    (void)c;
    if (a < 0x4000) return rom[a];
    if (a < 0x8000) return rom[((size_t)bank * 0x4000 + (a - 0x4000)) & 0xffff];
    if (a < 0x9000) return ram[a & 0xfff];
    if (a == 0x9001) return ym2151_status(&ym);
    if (a == 0xa001) {
        uint8_t r = 0;
        switch (submode) {
        case 0: r = slavedata[submode++]; break;
        case 1: r = slavedata[submode++]; status &= ~1; break;
        case 2: r = slavedata[submode++]; break;
        case 3: r = slavedata[submode++]; status &= ~2; break;
        case 4: r = status; break;
        }
        update_nmi();
        return r;
    }
    return 0;
}
static void mem_wr(void *c, uint16_t a, uint8_t v) {
    (void)c;
    if (a >= 0x8000 && a < 0x9000) { ram[a & 0xfff] = v; return; }
    if (a == 0x9000) { ym2151_write(&ym, 0, v); return; }
    if (a == 0x9001) {
        ARCADE_YM_WRITES[ym.addr]++;
        if (ym.addr == 0x08 && (v & 0x78)) { keyons++; keych |= 1u << (v & 7); if (ARCADE_KEYON_HOOK) ARCADE_KEYON_HOOK(v & 7, ym.reg[0x28 + (v & 7)], ym.reg[0x30 + (v & 7)] >> 2, z.cycles); }
        ym2151_write(&ym, 1, v); return;
    }
    if (a == 0xa000) { submode = v & 15; return; }
    if (a == 0xa001) {
        switch (submode) {
        case 0: masterdata[submode++] = v & 15; break;
        case 1: masterdata[submode++] = v & 15; status |= 4; break;
        case 2: masterdata[submode++] = v & 15; break;
        case 3: masterdata[submode++] = v & 15; status |= 8; break;
        case 5: nmi_enabled = 0; break;
        case 6: nmi_enabled = 1; break;
        }
        update_nmi();
    }
}
static uint8_t io_rd(void *c, uint16_t p) { (void)c; (void)p; return 0xff; }
static void io_wr(void *c, uint16_t p, uint8_t v) { (void)c; (void)p; (void)v; }
static void on_irq(void *c, int s) { (void)c; z.irq_line = s; }
static void on_ct(void *c, int v) { (void)c; bank = ((v - 1) & 3) + 1; if (bank > 3) bank = 3; }

int arcade_ready(void) { return loaded; }
void arcade_reset(void) {
    memset(ram, 0, sizeof ram); memset(slavedata, 0, 4); memset(masterdata, 0, 4);
    status = submode = mainmode = 0; nmi_enabled = 0; nmi_req = 0; bank = 1;
    memset(&z, 0, sizeof z);
    z.rd = mem_rd; z.wr = mem_wr; z.in = io_rd; z.out = io_wr;
    z80_reset(&z);
    ym2151_init(&ym, CLOCK);
    ym.irq = on_irq; ym.ct = on_ct;
}
int arcade_load_rom(const uint8_t *r, size_t n) {
    if (n != 0x10000) return 0;
    if (!(r[0] == 0xf3 && r[1] == 0xed && r[2] == 0x56)) return 0;   /* di; im 1: the sound program's start */
    memcpy(rom, r, n); loaded = 1; arcade_reset();
    return 1;
}
int arcade_load_zip(const char *zp, char *err, size_t errn) {
    size_t n; uint8_t *d = zip_read(zp, "b22-14.43", &n);
    if (!d) { snprintf(err, errn, "b22-14.43 (the sound program) was not found in %s", zp); return 0; }
    int ok = arcade_load_rom(d, n); free(d);
    if (!ok) snprintf(err, errn, "b22-14.43 in %s is not the Rainbow Islands sound program", zp);
    return ok;
}

void arcade_command(uint8_t cmd) {         /* as the main CPU does: two nibbles into ports 0 and 1 */
    slavedata[0] = cmd & 15; slavedata[1] = cmd >> 4; status |= 1; nmi_req = 1;
    update_nmi();
}
long arcade_keyons(void) { return keyons; }
long arcade_cycles(void) { return z.cycles; }
uint32_t arcade_keyon_channels(void) { uint32_t k = keych; keych = 0; return k; }

void arcade_render(int16_t *out, int n, int rate, float gain) {
    if (!loaded) return;
    static double frac; static float pl, pr, cl, cr;
    double step = (CLOCK / 64.0) / rate;          /* chip samples per output sample */
    for (int i = 0; i < n; i++) {
        frac += step;
        while (frac >= 1.0) {
            frac -= 1.0;
            z80_run(&z, 64);                       /* 64 Z80 cycles per chip sample (both at 4 MHz) */
            pl = cl; pr = cr; ym2151_sample(&ym, &cl, &cr);
        }
        float l = (pl + (cl - pl) * (float)frac) * gain * 6000.f, r = (pr + (cr - pr) * (float)frac) * gain * 6000.f;
        int a = out[2 * i] + (int)l, b = out[2 * i + 1] + (int)r;
        out[2 * i] = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
        out[2 * i + 1] = (int16_t)(b > 32767 ? 32767 : b < -32768 ? -32768 : b);
    }
}

/* ---- ZIP ---- */
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
uint8_t *zip_read(const char *zp, const char *member, size_t *outn) {
    FILE *f = ri_fopen(zp, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long fl = ftell(f); fseek(f, 0, SEEK_SET);
    if (fl < 22 || fl > (256L << 20)) { fclose(f); return NULL; }
    uint8_t *z8 = malloc((size_t)fl);
    if (fread(z8, 1, (size_t)fl, f) != (size_t)fl) { fclose(f); free(z8); return NULL; }
    fclose(f);
    uint8_t *res = NULL;
    long e = fl - 22;
    while (e >= 0 && le32(z8 + e) != 0x06054b50) e--;                     /* end of central directory */
    if (e < 0) goto done;
    uint32_t cd = le32(z8 + e + 16), cnt = le16(z8 + e + 10);
    for (uint32_t k = 0, p = cd; k < cnt && p + 46 <= (uint32_t)fl; k++) {
        if (le32(z8 + p) != 0x02014b50) break;
        uint16_t method = le16(z8 + p + 10), nl = le16(z8 + p + 28), xl = le16(z8 + p + 30), cl = le16(z8 + p + 32);
        uint32_t csize = le32(z8 + p + 20), usize = le32(z8 + p + 24), lho = le32(z8 + p + 42);
        const char *name = (const char *)z8 + p + 46;
        const char *base = name; for (int i = 0; i < nl; i++) if (name[i] == '/' || name[i] == '\\') base = name + i + 1;
        size_t bl = (size_t)(name + nl - base), ml = strlen(member);
        int match = bl == ml; for (size_t i = 0; match && i < ml; i++) match = tolower((unsigned char)base[i]) == tolower((unsigned char)member[i]);
        if (match && lho + 30 <= (uint32_t)fl && le32(z8 + lho) == 0x04034b50) {
            uint32_t data = lho + 30 + le16(z8 + lho + 26) + le16(z8 + lho + 28);
            if (data + csize > (uint32_t)fl) break;
            if (method == 0) { res = malloc(usize ? usize : 1); memcpy(res, z8 + data, usize); *outn = usize; }
            else if (method == 8) { size_t on; res = ri_inflate(z8 + data, csize, &on); if (res) *outn = on; }
            break;
        }
        p += 46 + nl + xl + cl;
    }
done:
    free(z8);
    return res;
}

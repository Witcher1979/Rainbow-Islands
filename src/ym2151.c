/* Yamaha YM2151 (OPM) FM sound chip (see ym2151.h). */
#include "ym2151.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define SIN_BITS 12
static float sin_tab[1 << SIN_BITS], att_tab[1024];
static int tabs;
static void make_tables(void) {
    for (int i = 0; i < (1 << SIN_BITS); i++) sin_tab[i] = (float)sin(2 * M_PI * i / (1 << SIN_BITS));
    for (int i = 0; i < 1024; i++) att_tab[i] = (float)pow(2.0, -i / 64.0);     /* 0.09375 dB steps */
    att_tab[1023] = 0;
    tabs = 1;
}

void ym2151_init(YM2151 *y, double clock) {
    if (!tabs) make_tables();
    memset(y, 0, sizeof *y);
    y->clock = clock;
    for (int i = 0; i < 32; i++) { y->op[i].att = 1023; y->op[i].state = 3; }
    y->noise_lfsr = 1; y->lfo_rand = 0x12345;
}

static void update_irq(YM2151 *y) {
    int s = (y->flag_a && (y->reg[0x14] & 4)) || (y->flag_b && (y->reg[0x14] & 8));
    if (s != y->irq_state) { y->irq_state = s; if (y->irq) y->irq(y->ctx, s); }
}

static void key(YM2151 *y, int ch, int mask) {
    static const int slot_of_bit[4] = {0, 2, 1, 3};          /* bits 3..6: M1, C1, M2, C2 */
    for (int b = 0; b < 4; b++) {
        YmOp *o = &y->op[slot_of_bit[b] * 8 + ch];
        int on = (mask >> b) & 1;
        if (on && !o->keyed) { o->keyed = 1; o->state = 0; o->phase = 0; }
        else if (!on && o->keyed) { o->keyed = 0; o->state = 3; }
    }
}

void ym2151_write(YM2151 *y, int port, uint8_t v) {
    if (!(port & 1)) { y->addr = v; return; }
    int a = y->addr;
    y->reg[a] = v;
    switch (a) {
    case 0x08: key(y, v & 7, (v >> 3) & 15); break;
    case 0x14:
        if (v & 0x10) y->flag_a = 0;
        if (v & 0x20) y->flag_b = 0;
        if ((v & 1) && !y->ta_run) y->timer_a = 1024 - (y->reg[0x10] << 2 | (y->reg[0x11] & 3));
        if ((v & 2) && !y->tb_run) { y->timer_b = 256 - y->reg[0x12]; y->tb_sub = 0; }
        y->ta_run = v & 1; y->tb_run = (v >> 1) & 1;
        update_irq(y);
        break;
    case 0x1b: if (y->ct) y->ct(y->ctx, v >> 6); break;
    case 0x01: if (v & 2) y->lfo_phase = 0; break;
    }
}
uint8_t ym2151_status(YM2151 *y) { return (uint8_t)(y->flag_a | y->flag_b << 1); }

static int keycode(YM2151 *y, int ch) { return (y->reg[0x28 + ch] >> 2) & 31; }

static int eff_rate(YM2151 *y, int opi, int rate) {
    if (!rate) return 0;
    int ch = opi & 7, ks = y->reg[0x80 + opi] >> 6;
    int r = rate * 2 + (keycode(y, ch) >> (3 - ks));
    return r > 63 ? 63 : r;
}
static void env_clock(YM2151 *y) {
    static const uint8_t inc_tab[4][8] = {{0,1,0,1,0,1,0,1},{0,1,0,1,1,1,0,1},{0,1,1,1,0,1,1,1},{0,1,1,1,1,1,1,1}};
    uint32_t cnt = y->eg_counter;
    for (int i = 0; i < 32; i++) {
        YmOp *o = &y->op[i];
        int rate;
        switch (o->state) {
        case 0: rate = y->reg[0x80 + i] & 31; break;
        case 1: rate = y->reg[0xa0 + i] & 31; break;
        case 2: rate = y->reg[0xc0 + i] & 31; break;
        default: rate = (y->reg[0xe0 + i] & 15) * 2 + 1; break;
        }
        int r = eff_rate(y, i, rate);
        if (o->state == 0 && r >= 62) { o->att = 0; o->state = 1; continue; }
        if (!r) continue;
        int inc;
        if (r < 48) {
            int shift = 11 - (r >> 2);
            if (cnt & ((1u << shift) - 1)) continue;
            inc = inc_tab[r & 3][(cnt >> shift) & 7];
        } else inc = inc_tab[r & 3][cnt & 7] << ((r >> 2) - 12);
        if (!inc) continue;
        if (o->state == 0) {
            o->att += (~o->att * inc) >> 4;
            if (o->att <= 0) { o->att = 0; o->state = 1; }
        } else {
            o->att += inc;
            if (o->att > 1023) o->att = 1023;
            if (o->state == 1) {
                int d1l = y->reg[0xe0 + i] >> 4, sl = d1l == 15 ? 0x3e0 : d1l << 5;
                if (o->att >= sl) o->state = 2;
            }
        }
    }
}

static double note_freq(YM2151 *y, int ch) {
    static const double ni[16] = {0, 1, 2, 2, 3, 4, 5, 5, 6, 7, 8, 8, 9, 10, 11, 11};
    int kc = y->reg[0x28 + ch] & 0x7f, kf = y->reg[0x30 + ch] >> 2;
    double semi = (kc >> 4) * 12 + ni[kc & 15] + kf / 64.0 - (4 * 12 + 8);
    return 440.0 * (y->clock / 3579545.0) * pow(2.0, semi / 12.0);
}

void ym2151_sample(YM2151 *y, float *outl, float *outr) {
    double sr = y->clock / 64.0;
    /* timers */
    if (y->ta_run && --y->timer_a <= 0) {
        y->timer_a = 1024 - (y->reg[0x10] << 2 | (y->reg[0x11] & 3));
        if (y->reg[0x14] & 4) { y->flag_a = 1; update_irq(y); }
    }
    if (y->tb_run && ++y->tb_sub >= 16) {
        y->tb_sub = 0;
        if (--y->timer_b <= 0) { y->timer_b = 256 - y->reg[0x12]; if (y->reg[0x14] & 8) { y->flag_b = 1; update_irq(y); } }
    }
    /* envelopes every 3 samples */
    if (++y->eg_sub >= 3) { y->eg_sub = 0; y->eg_counter++; env_clock(y); }
    /* LFO */
    int lfrq = y->reg[0x18];
    double lf = 0.008 * (y->clock / 3579545.0) * pow(2.0, lfrq * 12.7 / 255.0);
    double lp = y->lfo_phase + lf / sr;
    if (lp >= 1) { lp -= floor(lp); y->lfo_rand = y->lfo_rand * 1103515245u + 12345u; y->lfo_noise = (float)((y->lfo_rand >> 16) & 0xff) / 127.5f - 1; }
    y->lfo_phase = lp;
    float pm, am;
    switch (y->reg[0x1b] & 3) {
    case 0: pm = (float)(lp * 2 - 1); am = (float)(1 - lp); break;                    /* saw */
    case 1: pm = lp < 0.5 ? 1.f : -1.f; am = lp < 0.5 ? 1.f : 0.f; break;             /* square */
    case 2: pm = (float)(lp < 0.25 ? lp * 4 : lp < 0.75 ? 2 - lp * 4 : lp * 4 - 4); am = (float)(lp < 0.5 ? 1 - lp * 2 : lp * 2 - 1); break;
    default: pm = y->lfo_noise; am = (y->lfo_noise + 1) * 0.5f; break;
    }
    /* PMD/AMD share register $19 (bit 7 selects); keep the last of each */
    static const float pms_cents[8] = {0, 5, 10, 20, 50, 100, 400, 700};
    float pmd = (y->reg[0x19] & 0x80) ? (y->reg[0x19] & 0x7f) / 127.f : 0, amd = (y->reg[0x19] & 0x80) ? 0 : (y->reg[0x19] & 0x7f) / 127.f;
    /* noise */
    int nf = y->reg[0x0f] & 31;
    y->noise_acc += 1.0 / (32 - nf + 1) * 2;
    while (y->noise_acc >= 1) { y->noise_acc -= 1; uint32_t b = ((y->noise_lfsr >> 0) ^ (y->noise_lfsr >> 3)) & 1; y->noise_lfsr = (y->noise_lfsr >> 1) | b << 16; y->noise_out = (y->noise_lfsr & 1) ? 1.f : -1.f; }
    float L = 0, R = 0;
    for (int ch = 0; ch < 8; ch++) {
        uint8_t rc = y->reg[0x20 + ch];
        if (!(rc & 0xc0)) continue;
        int con = rc & 7, fb = (rc >> 3) & 7;
        int pms = (y->reg[0x38 + ch] >> 4) & 7, ams = y->reg[0x38 + ch] & 3;
        double f = note_freq(y, ch);
        if (pms && pmd) f *= pow(2.0, pm * pmd * pms_cents[pms] / 1200.0);
        static const double dt2r[4] = {1.0, 1.41421356, 1.57, 1.73};
        float o[4];                                              /* outputs by slot 0 M1, 1 M2, 2 C1, 3 C2 */
        static const int order[4] = {0, 2, 1, 3};                 /* M1, C1, M2, C2 */
        for (int k = 0; k < 4; k++) {
            int s = order[k], i = s * 8 + ch;
            YmOp *op = &y->op[i];
            int mul = y->reg[0x40 + i] & 15, dt1 = (y->reg[0x40 + i] >> 4) & 7, dt2 = y->reg[0xc0 + i] >> 6;
            double fo = f * dt2r[dt2] * (mul ? mul : 0.5);
            if (dt1 & 3) fo *= 1.0 + ((dt1 & 4) ? -1 : 1) * (dt1 & 3) * 0.0008 * (1 + keycode(y, ch) / 16.0);
            op->phase += (uint32_t)(fo / (y->clock / 64.0) * 4294967296.0);
            /* modulation input */
            float mod;
            if (s == 0) mod = fb ? (op->out1 + op->out2) * 8.f / (float)(1 << (10 - fb)) : 0.f;   /* M1 feedback */
            else {
                switch (con) {
                case 0: mod = s == 2 ? o[0] : s == 1 ? o[2] : o[1]; break;
                case 1: mod = s == 2 ? 0 : s == 1 ? o[0] + o[2] : o[1]; break;
                case 2: mod = s == 2 ? 0 : s == 1 ? o[2] : o[0] + o[1]; break;
                case 3: mod = s == 2 ? o[0] : s == 1 ? 0 : o[2] + o[1]; break;
                case 4: mod = s == 2 ? o[0] : s == 1 ? 0 : o[1]; break;
                case 5: mod = o[0]; break;
                case 6: mod = s == 2 ? o[0] : 0; break;
                default: mod = 0; break;
                }
                mod *= 4.f;                                        /* full-scale modulator: +-4 cycles */
            }
            int att = op->att + ((y->reg[0x60 + i] & 0x7f) << 3);
            if (ams && (y->reg[0xa0 + i] & 0x80) && amd) { static const int amsd[4] = {0, 128, 256, 512}; att += (int)(am * amd * amsd[ams]); }
            float v;
            if (att >= 1023) v = 0;
            else {
                double pc = (double)op->phase / 4294967296.0 + mod;
                uint32_t ph = (uint32_t)((pc - floor(pc)) * (1 << SIN_BITS)) & ((1 << SIN_BITS) - 1);
                v = sin_tab[ph] * att_tab[att];
                if (ch == 7 && s == 3 && (y->reg[0x0f] & 0x80)) v = y->noise_out * att_tab[att];
            }
            if (s == 0) { op->out2 = op->out1; op->out1 = v; }
            o[s] = v;
        }
        float out;
        switch (con) {
        case 0: case 1: case 2: case 3: out = o[3]; break;
        case 4: out = o[2] + o[3]; break;
        case 5: case 6: out = o[2] + o[1] + o[3]; break;
        default: out = o[0] + o[2] + o[1] + o[3]; break;
        }
        if (rc & 0x40) L += out;
        if (rc & 0x80) R += out;
    }
    *outl = L; *outr = R;
}

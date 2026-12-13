#ifndef RI_YM2151_H
#define RI_YM2151_H
/* Yamaha YM2151 (OPM) FM sound chip: 8 channels x 4 operators, 8 algorithms, envelopes, LFO, noise,
   timers A/B with IRQ, CT output pins. Generates at the chip's own rate (clock / 64). */
#include <stdint.h>

typedef struct {
    uint32_t phase; int att, state, keyed;   /* state: 0 attack 1 decay1 2 decay2 3 release */
    float out1, out2;                        /* last outputs (feedback on M1) */
} YmOp;

typedef struct YM2151 {
    double clock;
    uint8_t reg[256], addr;
    YmOp op[32];                             /* op index = slot * 8 + channel; slot 0 M1, 1 M2, 2 C1, 3 C2 */
    uint32_t eg_counter; int eg_sub;
    double lfo_phase; uint32_t lfo_rand; float lfo_noise;
    uint32_t noise_lfsr; double noise_acc; float noise_out;
    int timer_a, timer_b;                    /* counters in chip samples (A) / 16-sample units (B) */
    int ta_run, tb_run, flag_a, flag_b, tb_sub;
    void (*irq)(void *ctx, int state);
    void (*ct)(void *ctx, int value);        /* CT1/CT2 pins (register $1B bits 6-7, as 0..3) */
    void *ctx;
    int irq_state;
} YM2151;

void ym2151_init(YM2151 *y, double clock);
void ym2151_write(YM2151 *y, int port, uint8_t v);   /* port 0: address, 1: data */
uint8_t ym2151_status(YM2151 *y);
void ym2151_sample(YM2151 *y, float *l, float *r);   /* one sample at clock/64 Hz (also advances timers) */
#endif

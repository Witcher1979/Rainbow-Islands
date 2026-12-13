#ifndef RI_Z80_H
#define RI_Z80_H
/* Zilog Z80 CPU (for the arcade sound board). Documented instructions plus the common undocumented ones
   (IXH/IXL, SLL, DDCB copies), cycle counts per instruction. Memory and I/O through callbacks. */
#include <stdint.h>

typedef struct Z80 {
    uint8_t a, f, b, c, d, e, h, l;
    uint8_t a_, f_, b_, c_, d_, e_, h_, l_;
    uint16_t ix, iy, sp, pc;
    uint8_t i, r, iff1, iff2, im, halted;
    int irq_line;             /* level-triggered maskable interrupt (data bus value 0xff: RST 38 in IM 0/1) */
    int nmi_pending;          /* edge: taken before the next instruction */
    int ei_delay;             /* EI takes effect after the next instruction */
    long cycles;
    void *ctx;
    uint8_t (*rd)(void *ctx, uint16_t a);
    void (*wr)(void *ctx, uint16_t a, uint8_t v);
    uint8_t (*in)(void *ctx, uint16_t port);
    void (*out)(void *ctx, uint16_t port, uint8_t v);
} Z80;

void z80_reset(Z80 *z);
int  z80_step(Z80 *z);                 /* one instruction (or interrupt); returns T-states used */
void z80_run(Z80 *z, long cycles);     /* run until at least `cycles` more T-states have passed */
#endif

/* cpu_run for builds without translated code: every instruction goes through the interpreter.
   Same semantics, timing and results as the recompiled build (validated against the reference emulator). */
#include "m68k_rt.h"

int rt_is_translated(uint32_t pc) { (void)pc; return 0; }

int cpu_run(void) {
    for (;;) {
        while (STOPPED) {                       /* identical to the generated dispatcher's stopped loop */
            if (BATCH >= RT_BATCH) { int r = rt_end_batch(); BATCH = 0; if (r == 2) return 0; if (r == 1) break; }
            BATCH++; CYCLES += 4;
        }
        if (rt_interpret() == 2) return 0;
    }
}

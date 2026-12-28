#include "rx.h"
static inline uintptr_t __get_tp() { uintptr_t tp; __asm__ ("movq %%gs:(%1),%0" : "=r"(tp) : "r"(rx_tp_offset)); return tp; }
#define MC_PC gregs[REG_RIP]

/* The MIPS FPU traps on denormals, which a filter's fading tail is full of: each thread that computes
 * sound calls this first, to have them flushed to zero. Nothing on the host. */
#ifndef FPU_H
#define FPU_H

static inline void flush_denormals(void) {
#if defined(__mips__)
    unsigned fcsr; /* FS, bit 24 */
    __asm__ volatile("cfc1 %0, $31" : "=r"(fcsr));
    fcsr |= 1u << 24;
    __asm__ volatile("ctc1 %0, $31" : : "r"(fcsr));
#endif
}

#endif

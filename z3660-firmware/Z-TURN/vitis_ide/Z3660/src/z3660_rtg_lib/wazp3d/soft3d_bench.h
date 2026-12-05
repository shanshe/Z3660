/* soft3d_bench.h - Performance instrumentation for SOFT3D.
 * Enable with -DSOFT3D_BENCH. Revertible: without the define, all macros
 * are no-ops with no cost or code.
 *
 * Measures ONLY the time inside the section delimited by START/END using
 * CLOCK_MONOTONIC (ns). Accumulates total+calls and every 10s prints the
 * average to the console and resets.
 *
 * Usage per function:
 *   #ifdef SOFT3D_BENCH
 *   SOFT3D_BENCH_DECLARE(MiFunc_neon);
 *   SOFT3D_BENCH_DECLARE(MiFunc_scalar);
 *   #endif
 *   ...
 *   SOFT3D_BENCH_START(MiFunc_neon);
 *   ... NEON loop ...
 *   SOFT3D_BENCH_END(MiFunc_neon);
 *   SOFT3D_BENCH_START(MiFunc_scalar);
 *   ... scalar loop ...
 *   SOFT3D_BENCH_END(MiFunc_scalar);
 *
 * To compare NEON vs scalar over the same data, also define
 * -DSOFT3D_BENCH_FORCE_SCALAR: disables the NEON blocks and lets the scalar
 * loop process everything, so the scalar average is comparable.
 */
#ifndef SOFT3D_BENCH_H
#define SOFT3D_BENCH_H

#include <stdint.h>
#include <stdio.h>

#ifdef SOFT3D_BENCH

typedef struct {
    const char *name;
    uint64_t total_ns;
    uint64_t calls;
    uint64_t last_print_ns;
} soft3d_bench_t;

/* High-resolution clock depending on platform:
 *  - Z3660 firmware (Xilinx Zynq Cortex-A9, ARM32): reads the Zynq Global
 *    Timer (0xF8F00200) directly by memory address. It is the same counter
 *    used by XTime_GetTime of the BSP, but without depending on xtime_l.h
 *    (the RTG library does not include the BSP paths). The frequency is given
 *    by the global counts_per_second defined by the firmware main.c.
 *  - Host (arm64/x86): clock_gettime(CLOCK_MONOTONIC).
 * The __arm__ guard (without __aarch64__) distinguishes the firmware ARM32
 * from the host arm64, same as soft3d56.c does. */
#if defined(__arm__) && !defined(__aarch64__)
#include <stdint.h>
extern uint32_t counts_per_second;
#define ZYNQ_GT_BASE 0xF8F00200UL   /* Zynq-7000 Global Timer */
static inline uint64_t soft3d_bench_now_ns(void) {
    /* GTCR1 is a 64-bit counter; double-read the high to avoid tearing when
     * reading low/high separately on ARM32. */
    uint32_t lo, hi, hi2;
    do {
        hi  = *(volatile uint32_t *)(ZYNQ_GT_BASE + 0x08);
        lo  = *(volatile uint32_t *)(ZYNQ_GT_BASE + 0x04);
        hi2 = *(volatile uint32_t *)(ZYNQ_GT_BASE + 0x08);
    } while (hi != hi2);
    uint64_t t = ((uint64_t)hi << 32) | lo;
    return t * 1000000000ULL / (uint64_t)counts_per_second;
}
#else
#include <time.h>
static inline uint64_t soft3d_bench_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}
#endif

static inline void soft3d_bench_add(soft3d_bench_t *b, uint64_t ns) {
    b->total_ns += ns;
    b->calls++;
    uint64_t now = soft3d_bench_now_ns();
    if (now - b->last_print_ns >= 10000000000ULL) {   /* 10 s */
        double avg = b->calls ? (double)b->total_ns / (double)b->calls : 0.0;
        printf("[bench] %-28s calls=%8llu avg=%8.1f ns/call (%7.2f us)\n",
               b->name, (unsigned long long)b->calls, avg, avg / 1000.0);
        b->total_ns = 0;
        b->calls = 0;
        b->last_print_ns = now;
    }
}

/* Declare a benchmark entry (file scope) */
#define SOFT3D_BENCH_DECLARE(name) \
    static soft3d_bench_t bench_##name = { #name, 0, 0, 0 }

/* Start measurement (declares a local variable) */
#define SOFT3D_BENCH_START(name) \
    uint64_t _bench_start_##name = soft3d_bench_now_ns()

/* Close measurement and accumulate */
#define SOFT3D_BENCH_END(name) \
    do { \
        uint64_t _bench_end_##name = soft3d_bench_now_ns(); \
        soft3d_bench_add(&bench_##name, \
                         _bench_end_##name - _bench_start_##name); \
    } while (0)

#else   /* !SOFT3D_BENCH: no-ops, cero coste */
#define SOFT3D_BENCH_DECLARE(name)
#define SOFT3D_BENCH_START(name) do {} while (0)
#define SOFT3D_BENCH_END(name)   do {} while (0)
#endif

#endif

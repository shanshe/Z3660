/*
 * rtg_hal.h - Hardware abstraction layer (HAL) for the RTG library
 *
 * The RTG library must not access physical hardware memory directly.
 * All access to the card registers goes through these functions, which the
 * host project implements:
 *
 *  - Z3660 (firmware): delegates to write_rtg_register()/read_rtg_register() of
 *    rtg.c.
 *  - Emulator (Copperline, Amiberry, FS-UAE...): writes/reads into its simulated
 *    register memory.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RTG_HAL_H_
#define RTG_HAL_H_

#include <stdint.h>

/* Writes an RTG card register. addr is the address relative to the
 * RTG space (offset). */
void rtg_hal_write_reg(uint32_t addr, uint32_t val);

/* Writes the value into the memory of an RTG card register. addr is the address relative to the
 * RTG space (offset). */
void rtg_hal_write_value_to_reg(uint32_t addr, uint32_t val);

/* Reads the value directly from the memory of an RTG card register, WITHOUT
 * going through the handler switch (dispatcher). It is the symmetric of
 * rtg_hal_write_value_to_reg. In the firmware it reads *(uint32_t*)(rtg_base + addr);
 * on host it reads g_regs[]. The dispatcher uses it for the read pass, avoiding
 * recursion when replacing the read_rtg_register() switch with the dispatcher. */
uint32_t rtg_hal_read_value_from_reg(uint32_t addr);

/* Reads an RTG card register. addr is the address relative to the RTG space
 * (offset). */
uint32_t rtg_hal_read_reg(uint32_t addr);

/* Returns a pointer to the RTG memory at position offset (relative to the
 * 128 MB base reserved by the host). The host implements:
 *  - Z3660 (firmware): (void *)(rtg_base + offset)
 *  - Emulator: pointer to its simulated memory
 * The valid offsets are in rtg_memmap.h (RTG_OFF_*). */
void *rtg_hal_mem_ptr(uintptr_t offset);

/* Translates a 32-bit global Amiga pointer to a host pointer. Amiga pointers
 * can point to the RTG (autoconfig base: 0x10000000/0x40000000/
 * 0x50000000) or to the CPURAM (0x08000000-0x0FFFFFFF). The host distinguishes
 * by range and translates to the real pointer.
 *  - Z3660 (ARM32 firmware): identity, (void *)amiga_addr (the offset IS the
 *    pointer, no translation).
 *  - 64-bit emulator: translates according to the zone (RTG or CPURAM) to its memory. */
void *rtg_hal_amiga_ptr(uint32_t amiga_addr);

/* Inverse translation: converts a host pointer back to a 32-bit Amiga address
 * (to send it to the Amiga). It is the inverse of rtg_hal_amiga_ptr.
 *  - Z3660 (ARM32 firmware): identity, (uint32_t)(uintptr_t)ptr.
 *  - 64-bit emulator: translates the host pointer to its Amiga address. */
uint32_t rtg_hal_amiga_ptr_inv(const void *ptr);

/* Cache flush over a memory range, so the DMA/VDMA (which reads the
 * framebuffer via AXI) sees the CPU writes. The host implements it:
 *  - Z3660 (firmware): Xil_L1DCacheFlushRange + Xil_L2CacheFlushRange
 *  - Host emulator: no-op (or the equivalent of its platform) */
void rtg_hal_flush_cache(uintptr_t addr, uint32_t len);
/* Drops what the CPU has cached for a range the GPU wrote through HP3, so a read of it returns
 * the GPU's data and not a stale line. */
void rtg_hal_invalidate_cache(uintptr_t addr, uint32_t len);

#endif /* RTG_HAL_H_ */

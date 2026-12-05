/*
 * pl_mpeg_hal.h - Hardware abstraction layer for the MPEG decoder
 *
 * The PL_MPEG decoder and the RTG library's YUV→ARGB conversion are
 * portable. The only hardware-dependent part is the cache flush (on the
 * Z3660, Xil_L2CacheFlushRange). The host project (firmware or emulator) must
 * implement plm_hal_flush_cache().
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PL_MPEG_HAL_H_
#define PL_MPEG_HAL_H_

#include <stdint.h>

/* Cache flush over a memory range. The host implements it:
 *  - Z3660 (firmware): Xil_L2CacheFlushRange(addr, len)
 *  - Host emulator: no-op (or the equivalent of its platform) */
void plm_hal_flush_cache(uintptr_t addr, uint32_t len);

#endif /* PL_MPEG_HAL_H_ */

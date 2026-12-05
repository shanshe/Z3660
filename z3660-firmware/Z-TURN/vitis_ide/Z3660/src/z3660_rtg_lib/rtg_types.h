/*
 * rtg_types.h
 *
 * Base types that the RTG library needs and that previously came from xil_types.h
 * (Xilinx BSP). They are defined here so that the library is portable.
 *
 * NOTE: UBYTE/UWORD/BOOL/BYTE/WORD/APTR/IPTR/TRUE are defined by Wazp3D.h (block
 * #else), so they are NOT redefined here to avoid conflicts. This header only
 * provides what is missing: ULONG, LONG, u8/u16/u32 and FALSE.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTG_TYPES_H_
#define RTG_TYPES_H_

#include <stdint.h>

typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
#ifndef FALSE
#define FALSE 0
#endif

#endif /* RTG_TYPES_H_ */

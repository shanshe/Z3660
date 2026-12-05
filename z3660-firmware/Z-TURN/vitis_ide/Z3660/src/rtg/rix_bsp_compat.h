/* rix_bsp_compat.h - the RasterIX peripheral addresses, for a tree whose BSP is
 * older than the core.
 *
 * The two peripherals the backend talks to live at fixed addresses in the block
 * design. The xsa export in design_1_wrapper/export/.../bspinclude/include/
 * xparameters.h says where:
 *
 *     PROCESSING_AV_SYSTEM_RIX_CMD_FIFO  0x7FC40000  (command FIFO)
 *     PROCESSING_AV_SYSTEM_RIX_CMD_DMA   0x7FCA0000  (command DMA)
 *
 * The BSP copy that Z3660/Makefile compiles against here is the beta 21 one and
 * does not declare either name, and regenerating it is out of scope: instead of
 * touching the BSP, the names are given the values the design actually uses.
 * If the block design ever moves them, this pair is the one place to change.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RIX_BSP_COMPAT_H_
#define RIX_BSP_COMPAT_H_

#ifndef XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR
#define XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR 0x7FC40000U
#endif

#ifndef XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_DMA_BASEADDR
#define XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_DMA_BASEADDR 0x7FCA0000U
#endif

#endif /* RIX_BSP_COMPAT_H_ */

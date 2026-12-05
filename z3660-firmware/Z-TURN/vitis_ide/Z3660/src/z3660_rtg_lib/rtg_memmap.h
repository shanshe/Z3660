/*
 * rtg_memmap.h - Memory map of the RTG library (offsets)
 *
 * All offsets are relative to the RTG memory base. The host project
 * reserves a 128 MB block and provides a pointer to its base; the library
 * uses these offsets to access each zone. The host gets the real pointer
 * via rtg_hal_mem_ptr(offset) (see rtg_hal.h).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RTG_MEMMAP_H_
#define RTG_MEMMAP_H_

/* Rasterizer version switch: 1 = Beta 21 (SOFT3D_* via REG_ZZ_SOFT3D_OP),
 * 0 = Library (W3D_* via REG_ZZ_W3D_OP). Must match the driver define
 * (Z3660_Wazp3D/Wazp3D.h). The dispatcher (rtg_reg_dispatch.c) and soft3d56.c use it. */
#define USE_BETA21_SOFT3D 0  /* 1 = Beta 21 (SOFT3D_*), 0 = Library (W3D_*) */

/* Main framebuffer offset */
#define RTG_OFF_FRAMEBUFFER        0x00200000

/* Scratch zone offset (shared GFXData structure) */
#define RTG_OFF_SCRATCH            0x03200000

/* Address adjustment used by the accelerator (dma_acc.c). It is not a base
 * offset, but an adjustment value added/subtracted to addresses. */
#define RTG_ADDR_ADJ               0x001F0000

/* Soft3D data zone offset */
#define RTG_OFF_SOFT3D_DATA3D      0x04200000

/* W3D_* layer data zone offset (struct W3DData). Free zone between
 * scratch (0x03200000) and data3d (0x04200000). */
#define RTG_OFF_W3D_DATA           0x04100000

/* Command ring shared with the library (w3d_queue.h).
 *
 * Two kilobytes above struct W3DData, not the 64 KB it used to be. The 68k reaches this memory
 * through its own window, and that window is aliased onto the same DDR as this side only as far as
 * it goes: the board showed the library writing the command at 0x54110020 while this side read
 * 0x1C110020 and found zeros, with struct W3DData at +0x04100000 working perfectly. So the window
 * ends somewhere between them, and the ring lives right next to what is known to work. */
#define RTG_OFF_W3D_QUEUE          0x04100800

/* Soft3D buffers offset (heap) */
#define RTG_OFF_SOFT3D_BUFFERS     (RTG_OFF_SOFT3D_DATA3D + 0x100000)

/* Size of the RTG memory reserved by the host (128 MB) */
#define RTG_MEM_SIZE               0x08000000

/* --- Audio constants (portable, do not depend on hardware) --- */
#define RTG_AUDIO_NUM_PERIODS      8
#define RTG_AUDIO_BYTES_PER_PERIOD 3840
#define RTG_AUDIO_TX_BUFFER_SIZE   (RTG_AUDIO_BYTES_PER_PERIOD * RTG_AUDIO_NUM_PERIODS)

#endif /* RTG_MEMMAP_H_ */

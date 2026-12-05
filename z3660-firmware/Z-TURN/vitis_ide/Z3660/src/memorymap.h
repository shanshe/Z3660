/*
 * memorymap.h
 *
 *  Created on: 15 ago. 2022
 *      Author: shanshe
 */

#ifndef MEMORYMAP_H_
#define MEMORYMAP_H_

#include <stdint.h>

#define AUDIO_NUM_PERIODS           8
#define AUDIO_BYTES_PER_PERIOD      3840

/* Default physical address of the RTG space (Zorro III) on the Z3660.
 * Used to initialize the global `rtg_base` variable in main.c.
 * Other projects (emulators) can point `rtg_base` to their own reserved
 * memory (e.g. with malloc) instead of using this constant. */
#define RTG_BASE                    0x18000000

/* Configurable base of the RTG space at runtime. The RTG library uses this
 * variable instead of the RTG_BASE constant, so the host project can relocate
 * the whole memory map (framebuffer, audio, ethernet, etc.) by pointing it to
 * the memory it reserves. It must be initialized BEFORE using any derived
 * address (normally in main, to RTG_BASE). */
extern uintptr_t rtg_base;

#define FRAMEBUFFER_ADDRESS         (rtg_base+0x00200000)
#define AUDIO_TX_BUFFER_SIZE        (AUDIO_BYTES_PER_PERIOD * AUDIO_NUM_PERIODS)

#define Z3_SCRATCH_ADDR             (rtg_base+0x03200000) // FIXME @ _Bnu
#define ADDR_ADJ                    0x001F0000 // FIXME @ _Bnu

#define Z3_SOFT3D_ADDR_DATA3D       (rtg_base+0x04200000)
#define Z3_SOFT3D_ADDR_BUFFERS      (Z3_SOFT3D_ADDR_DATA3D+0x100000)


#define AUDIO_TX_BUFFER_ADDRESS     (rtg_base+0x07CE0000) // default, changed by driver
#define AUDIO_RX_BUFFER_ADDRESS     (rtg_base+0x07D00000) // default, changed by driver
#define TX_BD_LIST_START_ADDRESS    (rtg_base+0x07E00000) //---------------------------------
#define RX_BD_LIST_START_ADDRESS    (rtg_base+0x07E60000) //                                 | <- 1 MB STRONG_ORDERED
#define RX_BACKLOG_ADDRESS          (rtg_base+0x07ED0000) // 32 * 2048 space (64 kB) --------
#define TX_FRAME_ADDRESS            (rtg_base+0x07EE0000)
#define RX_FRAME_ADDRESS            (rtg_base+0x07EF0000)
#define USB_DATA_ADDRESS            (rtg_base+0x07F00000)
/* Bounce/staging window. It used to start at +0x80000 (the middle of the first 2 MB of the
 * RTG window), which forces the port to split that megabyte into 4 KB pages - and a small
 * page's TEX/AP share bits with the physical address, so the attributes could not be encoded
 * at all (measured: permission fault at 0x50080000, l2[80]=TEX4 / l2[81]=TEX5, eight TLB
 * retries, JIT parked). At +0x100000 the window is its own 1 MB section, mapped exactly like
 * Z3660_emu maps the whole 2 MB of registers (one section, no subpages).
 * The window is now +0x100000..+0x1FFFFF (1 MB, ends where the framebuffer begins), so the
 * driver stages in pieces of at most 512 KB (PISCSI_BOUNCE_CHUNK). */
#define SCSI_NO_DMA_ADDRESS         (rtg_base+0x00100000)
#define BOOT_ROM_ADDRESS            (rtg_base+0x00006000)
#define BOOT_ROM_SIZE               0x20000
#define RX_FRAME_PAD 4
#define FRAME_SIZE 2048

#endif /* MEMORYMAP_H_ */

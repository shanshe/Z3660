/*
 * Platform glue for the portable RasterIX command layer (rasterix/rix_cmd.c).
 *
 * The library itself never touches a Xilinx header: it asks the platform for
 * absolute 32 bit register access. On the Z3660 that is plain Xil_In32/Xil_
 * Out32 on the AXI4-Stream FIFO that feeds RasterIX in the FPGA.
 *
 * The 3D renderer is not wired into the firmware yet, so nothing calls
 * rix_init() here. When it is, it should do:
 *
 *     rc = rix_init(XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR);
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
 * https://github.com/ToNi3141/RasterIX
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <stdint.h>

/* Only for the display base: the drivers can draw perfectly and still write into memory the video
 * output never reads, and that has already happened once. */
#include "../video.h"
#include <stdio.h>

#include "xparameters.h"
#include "xil_io.h"
#include "xtime_l.h"
#include "xil_cache.h"

#include "memorymap.h"     /* rtg_base */
#include "config_file.h"   /* config.autoconfig_rtg / _ram: where the RTG window is */

#include "rasterix/rix_cmd.h"
#include "../z3660_rtg_lib/wazp3d/soft3d_rasterix.h"   /* RIX3D_ENABLE */
#include "rix_bsp_compat.h"                            /* FIFO/DMA addresses */
#if !RIX3D_ENABLE
/* The BSP of this bitstream does not define the FIFO address at all - the core is not in the
 * FPGA - so give the name a value that can never be used: every path that would touch it returns
 * before reaching it (rix3d_init and rix_selftest_run both stop on RIX3D_ENABLE == 0). */
#ifndef XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR
 #define XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR 0u
#endif
#endif
#include "../video.h"

uint32_t rix_plat_fifo_base(void)
{
#if RIX3D_ENABLE
    return XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_FIFO_BASEADDR;
#else
    /* This bitstream has no RasterIX core - the address does not even exist in the BSP - so
     * nothing may be programmed here. rix3d_init() returns before calling this. */
    return 0u;
#endif
}

void rix3d_report_screen(void)
{
    const ZZ_VIDEO_STATE *v = &vs;

    printf("[RIX3D] screen: %ux%u hdiv %u vdiv %u, framebuffer %u bytes at %08X\n",
           (unsigned)v->vmode_hsize, (unsigned)v->vmode_vsize,
           (unsigned)v->vmode_hdiv, (unsigned)v->vmode_vdiv,
           (unsigned)v->framebuffer_size, (unsigned)(uintptr_t)v->framebuffer);
}

/* The width the video output actually scans, in pixels. The guest's bitmaps are often narrower
 * (a 640 wide window on a 1280 wide screen), and copying them to the screen needs this number, not
 * the bitmap's. */
uint32_t rix_plat_screen_width(void)
{
    const ZZ_VIDEO_STATE *v = &vs;

    return (uint32_t)v->vmode_hsize;
}

uint32_t rix_plat_display_base(void)
{
    const ZZ_VIDEO_STATE *v = &vs;

    return (uint32_t)(uintptr_t)v->framebuffer + (uint32_t)v->framebuffer_pan_offset;
}

uint32_t rix_plat_fb_phys(uint32_t amiga_addr)
{
    /* The RTG window is mapped by rtg_cache_policy_core0(): the Amiga address
     * ini*1MB + n maps onto rtg_base + n. Read only, nothing is changed here. */
    uint32_t window = 0x10000000u;

    if (config.autoconfig_rtg == 1)
    {
        window = config.autoconfig_ram ? 0x50000000u : 0x40000000u;
    }

    if (amiga_addr >= window)
    {
        return (uint32_t)rtg_base + (amiga_addr - window);
    }
    /* Already a physical DDR address (a bitmap in CPU RAM, for instance). */
    return amiga_addr;
}

uint32_t rix_plat_pool_base(void)
{
    /* GPU pool assigned in the block design to RasterIX_0/m_axi: 16 MiB at
     * 0x1E000000 (rtg_base + 0x06000000). */
    return 0x1E000000u;
}

/* On the Z3660 the DDR is identity mapped, so an address the GPU uses is already one the CPU can
 * read: both hooks are casts. They exist as functions because a host does not have that property
 * and needs to translate - see rix_plat_host.c in the z3660_rtg_host repo. */
uint32_t rix_plat_fb_dev(void *bm)
{
    return rix_plat_fb_phys((uint32_t)(uintptr_t)bm);
}

void *rix_plat_cpu_ptr(uint32_t addr)
{
    return (void *)(uintptr_t)addr;
}

uint32_t rix_plat_read32(uint32_t addr)
{
    return Xil_In32(addr);
}

void rix_plat_write32(uint32_t addr, uint32_t value)
{
    Xil_Out32(addr, value);
}

/* CPU/2 ticks, good enough to tell the bus from the core. */
uint64_t rix_plat_cycles(void)
{
    XTime t = 0;
    XTime_GetTime(&t);
    return (uint64_t)t;
}

/* The FIFO sits in a 1 MiB MMU section that the boot code leaves as Device
 * memory, where every store waits for its response: the transport measured 23
 * cycles per word. Normal non-cacheable keeps the writes posted, which is what a
 * register FIFO wants. */
#define RIX_SECTION_ATTR_NORM_NONCACHE 0x11DE2u

/* One 1 MB section, mapped as normal non-cacheable. Shared memory has to look the same to both
 * processors, and the only way to guarantee that is for neither of them to hold a copy: a section
 * the guest writes must not be cached by this side, or a read can be served from a line that
 * predates the write. That happened to the command ring, and it is why the same binary behaved
 * differently from one boot to the next. */
void rix_plat_map_uncached(uintptr_t addr)
{
    extern uint32_t *MMUTable_ptr;
    const uint32_t section = ((uint32_t)addr) >> 20;
    const uint32_t want = (((uint32_t)addr) & 0xFFF00000u) | RIX_SECTION_ATTR_NORM_NONCACHE;
    uint32_t before;

    if (MMUTable_ptr == 0)
    {
        return;
    }
    before = MMUTable_ptr[section];
    if (before != want)
    {
        MMUTable_ptr[section] = want;
        /* The boot code's finish_MMU_OP, without the data cache flush: only the
         * mapping of a window changed. */
        __asm__ volatile ("mcr p15, 0, %0, c8, c7, 1" :: "r" (0u));
        __asm__ volatile ("dsb" ::: "memory");
        __asm__ volatile ("isb");
    }
    printf("[RIX3D] section 0x%08X uncached: 0x%08X -> 0x%08X\n",
           (unsigned)(section << 20), (unsigned)before, (unsigned)MMUTable_ptr[section]);
}

void rix_plat_map_fifo(uintptr_t base)
{
    rix_plat_map_uncached(base);
}

/* The command list is written with the data cache on; the DMA reads DDR and does
 * not snoop it, so the lines have to go out before every transfer. */
void rix_plat_flush_dcache(uintptr_t addr, uint32_t bytes)
{
    if (bytes == 0u)
    {
        return;
    }
    Xil_DCacheFlushRange((UINTPTR)addr, (u32)bytes);
}

/* The DMA's registers live wherever the block design put them: read it from the
 * BSP instead of assuming, or a wrong guess reads nothing and takes an abort. */
uint32_t rix_plat_dma_base(void)
{
#ifdef XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_DMA_BASEADDR
    return (uint32_t)XPAR_PROCESSING_AV_SYSTEM_RIX_CMD_DMA_BASEADDR;
#else
    return 0u;
#endif
}

/*
 * RasterIX hardware self test.
 *
 * Draws a known triangle into the GPU pool and reads it back, so the whole
 * path can be validated in one shot: command FIFO, FrameStreamingCore framing,
 * CommandParser, triangle setup, rasterizer and the AXI master writing into
 * DDR. It touches nothing of the RTG: the pool at 0x1E000000 is outside every
 * allocation of memorymap.h and the GPU is not used by anything else yet.
 *
 * Set RIX_SELFTEST to 0 to take it out of the boot path.
 *
 * RasterIX is Copyright (c) 2023 ToNi3141, GPL-3.0-or-later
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

#ifndef RIX_SELFTEST_H_
#define RIX_SELFTEST_H_

/* Off normally. On ONLY to measure: block 4c0 is the one thing about the 3D path that cannot be
 * settled with the software or the simulation, because both lie about byte order. It also hangs
 * every two or three boots (the DMA sometimes never reports the transfer complete), and it hung
 * at block 4h the one time it was used, so the measurements are printed early on purpose: what a
 * hang takes with it is everything after it. */
#define RIX_SELFTEST 0

/* The GPU pool as mapped in the block design: 16 MiB at 0x1E000000
 * (rtg_base + 0x06000000). Must match assign_bd_address for RasterIX_0/m_axi. */
#define RIX_SELFTEST_POOL 0x1E000000u

/* Returns 0 when every check passed, a negative code otherwise. Prints a line
 * per check through z3660_printf. */
int rix_selftest_run(void);

#endif /* RIX_SELFTEST_H_ */

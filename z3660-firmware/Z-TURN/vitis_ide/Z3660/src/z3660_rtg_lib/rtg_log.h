/*
 * rtg_log.h
 *
 * Logging decoupled from the RTG library. Replaces the dependency on the
 * firmware's debug_console.h. The host project can define RTG_LOG_ENABLED
 * to compile logging into the library, or redefine RTG_LOG_PRINTF
 * for its own backend.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTG_LOG_H_
#define RTG_LOG_H_

#include <stdio.h>

#if defined(RTG_LOG_ENABLED)
#error "RTG_LOG_ENABLED must NOT be defined: it would break the runtime DRTG/DSOFT3D toggles"
#endif

/* Runtime debug flag. The firmware console (DRTG) toggles debug_console.debug_rtg,
 * which is wired to this variable in debug_console.c. The library only reads it,
 * so enabling/disabling debug at runtime does not require a rebuild. */
extern int rtg_debug;

#ifndef RTG_LOG_PRINTF
#define RTG_LOG_PRINTF printf
#endif

#define debug_printf(...) do { if (rtg_debug) RTG_LOG_PRINTF(__VA_ARGS__); } while (0)

/* Soft3D debug flag. Defined in the library; the firmware (or the host
 * project) can enable/disable it at runtime. */
extern int rtg_soft3d_debug;

#define DEBUG_SOFT3D(...) do { if (rtg_soft3d_debug) RTG_LOG_PRINTF(__VA_ARGS__); } while (0)
#define DEBUG_GL(fmt, ...) do { if (rtg_soft3d_debug) RTG_LOG_PRINTF("[GL-Tiny] " fmt "\n", ##__VA_ARGS__); } while (0)

#endif /* RTG_LOG_H_ */

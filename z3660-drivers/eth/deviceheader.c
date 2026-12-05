/*
   Device Header - ROMTAG

   (C) 2018 Henryk Richter <henryk.richter@gmx.net>

   taken from commandline (compiler options)
    -DDEVICENAME=blah.device
    -DDEVICEVERSION=45
    -DDEVICEREVISION=36
    -DDEVICEDATE=2.12.2012

*/

#include <exec/resident.h>
#include <exec/nodes.h>
#include <exec/initializers.h>
#include <exec/libraries.h>
#ifdef HAVE_VERSION_H
#include "version.h"
#endif
#include "compiler.h"
#include "device.h"

ASM LONG LibNull( void )
{
	return 0;
}

extern const char DeviceName[];
extern const char DeviceVersionString[];
extern const APTR DeviceInitTab[];

/* The ROM tag is found by scanning memory for RTC_MATCHWORD, so nothing in C
 * ever references it. At -Os the optimiser therefore discards it as dead code
 * (GCC 16 does; GCC 6.5 happened to keep it), and AmigaOS then never finds the
 * device: OpenDevice() fails and DevInit() is never called. Keep it alive.
 * __attribute__((used)) is GCC-only; other compilers keep it anyway. */
#ifdef __GNUC__
#define KEEP_SYMBOL __attribute__((used))
#else
#define KEEP_SYMBOL
#endif

static const struct Resident _00RomTag KEEP_SYMBOL = {
	RTC_MATCHWORD,
	( struct Resident* ) &_00RomTag,
	( struct Resident* ) &_00RomTag + 1,
	RTF_AUTOINIT,
	DEVICEVERSION,
	NT_DEVICE,
	0,
	(char*)DeviceName,
	(char*)DeviceVersionString+6,
	(APTR)DeviceInitTab
};

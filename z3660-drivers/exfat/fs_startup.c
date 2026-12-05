/*--------------------------------------------------------------------------

  exFAT filesystem for MorphOS:
  Copyright © 2014-2015 Rupert Hausberger

  FAT12/16/32 filesystem handler:
  Copyright © 2006 Marek Szyprowski
  Copyright © 2007-2008 The AROS Development Team

  exFAT implementation library:
  Copyright © 2010-2013 Andrew Nayenko


  This program is free software; you can redistribute it and/or modify it
  under the terms of the GNU General Public License as published by the Free
  Software Foundation; either version 2 of the License, or (at your option)
  any later version.

  This program is distributed in the hope that it will be useful, but WITHOUT
  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
  more details.

  You should have received a copy of the GNU General Public License along with
  this program; if not, write to the Free Software Foundation, Inc., 59
  Temple Place - Suite 330, Boston, MA  02111-1307, USA.

  The full GNU General Public License is included in this distribution in the
  file called LICENSE.

--------------------------------------------------------------------------*/

#include "include.h"

#ifdef __GNUC__
int __initlibraries = 0; /* no auto-libinit */
int __nocommandline = 1; /* no argc, argv */
#endif

#ifdef __MORPHOS__
int __abox__ = 1;
#endif

struct ExecBase *SysBase;

/*
 * SysBase lives at the fixed address 0x4. GCC models the deref as indexing an
 * array of size zero and flags a false -Warray-bounds, so silence it locally.
 */
static inline struct ExecBase *getSysbase(void)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
	struct ExecBase *sb = *(struct ExecBase **)4l;
#pragma GCC diagnostic pop
	return sb;
}

/*------------------------------------------------------------------------*/

LONG startup(void)
{
	SysBase = getSysbase();

	return handler();
}


/*
 * Shared Resource/DllGetVersion version information
 *
 * Copyright (C) 2004 Robert Shearman
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#pragma once

#include <ntverp.h>

#if (NTDDI_VERSION < NTDDI_LONGHORN)

/* Version from Windows Server 2003 SP2 */

#define WINE_FILEVERSION_MAJOR         6
#define WINE_FILEVERSION_MINOR         0
#define WINE_FILEVERSION_BUILD      3790
#define WINE_FILEVERSION_REVISION 3959

/* FIXME: when libs/wpp gets fixed to support concatenation we can remove
 * this and define it in version.rc */
#define WINE_FILEVERSION_STR "6.0.3790.3959"

#else

/* Keep the Shell interface at 6.0 and use the configured NT build/QFE. */

#define WINE_FILEVERSION_MAJOR         6
#define WINE_FILEVERSION_MINOR         0
#define WINE_FILEVERSION_BUILD      VER_PRODUCTBUILD
#define WINE_FILEVERSION_REVISION   VER_PRODUCTBUILD_QFE

/* FIXME: when libs/wpp gets fixed to support concatenation we can remove
 * this and define it in version.rc */
#define WINE_FILEVERSION_STR_I(build, revision) "6.0." #build "." #revision
#define WINE_FILEVERSION_STR_II(build, revision) WINE_FILEVERSION_STR_I(build, revision)
#define WINE_FILEVERSION_STR WINE_FILEVERSION_STR_II(WINE_FILEVERSION_BUILD, WINE_FILEVERSION_REVISION)

#endif // NTDDI_VERSION

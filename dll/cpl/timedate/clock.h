/*
 * PROJECT:    RC95-OS Time and Date Control Panel
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Analog clock renderer
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once

#include "clock_core.h"

VOID TdDrawClock(HDC dc, const RECT *rect, const SYSTEMTIME *time);

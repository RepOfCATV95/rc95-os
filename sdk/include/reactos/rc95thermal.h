/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    RC95 critical thermal shutdown reason
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95
 */
#pragma once
/* Customer-defined bugcheck, not a Windows ABI constant. Parameters 1 and
 * 2 carry the measured and critical ACPI temperatures in tenths of kelvin. */
#define RC95_THERMAL_SHUTDOWN 0xE0950001u

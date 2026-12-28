/*
 * PROJECT:    Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Verify a loaded hive's canonical system-partition path
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once
#include <wchar.h>

int BcdIsCanonicalLivePath(const wchar_t *Partition, const wchar_t *HivePath);

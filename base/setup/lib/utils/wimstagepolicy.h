/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Private WIM staging journal record policy
 */

#pragma once

typedef enum _WIM_STAGE_RECORD_PATH
{
    WimStageOtherPath,
    WimStageDirectoryPath,
    WimStageArchivePath,
    WimStageRollbackPath
} WIM_STAGE_RECORD_PATH;

typedef struct _WIM_STAGE_POLICY
{
    unsigned Step;
    unsigned State;
} WIM_STAGE_POLICY;

/* Every prefix is a valid power-loss boundary. Only rollback can follow
 * an incomplete or complete creation sequence, and no writes can follow
 * a terminal record. Kept free of NT types for standalone host tests. */
static __inline int
WimStageAcceptRecord(WIM_STAGE_POLICY *Policy, unsigned Kind, WIM_STAGE_RECORD_PATH Path)
{
    static const unsigned Sequence[] = {2, 12, 4, 1, 11, 3};

    if (Kind == 7 || Kind == 8)
    {
        if (Path != WimStageRollbackPath ||
            (Kind == 7 && Policy->State != 0) ||
            (Kind == 8 && Policy->State != 7))
            return 0;
        Policy->State = Kind;
        return 1;
    }

    if (Policy->State || Policy->Step >= sizeof(Sequence) / sizeof(Sequence[0]) ||
        Kind != Sequence[Policy->Step] ||
        Path != (Policy->Step < 3 ? WimStageDirectoryPath : WimStageArchivePath))
        return 0;
    ++Policy->Step;
    return 1;
}

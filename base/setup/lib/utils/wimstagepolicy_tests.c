/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Standalone WIM staging recovery policy tests
 *
 * Host: cc -std=c99 -Wall -Wextra -Werror wimstagepolicy_tests.c -o wimstagepolicy_tests
 */

#include <assert.h>
#include <stdio.h>
#include "wimstagepolicy.h"

int
main(void)
{
    static const unsigned Sequence[] = {2, 12, 4, 1, 11, 3};
    unsigned Cut, i;

    for (Cut = 0; Cut <= sizeof(Sequence) / sizeof(Sequence[0]); ++Cut)
    {
        WIM_STAGE_POLICY Policy = {0, 0};

        /* Simulate an interruption before or after each ownership record. */
        for (i = 0; i < Cut; ++i)
        {
            WIM_STAGE_RECORD_PATH Path = i < 3 ? WimStageDirectoryPath : WimStageArchivePath;
            assert(!WimStageAcceptRecord(&Policy, Sequence[i], WimStageOtherPath));
            assert(!WimStageAcceptRecord(&Policy, Sequence[i],
                       Path == WimStageDirectoryPath ? WimStageArchivePath : WimStageDirectoryPath));
            assert(WimStageAcceptRecord(&Policy, Sequence[i], Path));
        }

        assert(!WimStageAcceptRecord(&Policy, 5, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 6, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 8, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 9, WimStageArchivePath));
        assert(!WimStageAcceptRecord(&Policy, 7, WimStageOtherPath));
        assert(WimStageAcceptRecord(&Policy, 7, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 7, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 1, WimStageArchivePath));
        assert(WimStageAcceptRecord(&Policy, 8, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 8, WimStageRollbackPath));
        assert(!WimStageAcceptRecord(&Policy, 2, WimStageDirectoryPath));
    }

    {
        WIM_STAGE_POLICY Policy = {0, 0};
        assert(!WimStageAcceptRecord(&Policy, 1, WimStageArchivePath));
        assert(!WimStageAcceptRecord(&Policy, 12, WimStageDirectoryPath));
        assert(WimStageAcceptRecord(&Policy, 2, WimStageDirectoryPath));
        assert(!WimStageAcceptRecord(&Policy, 4, WimStageDirectoryPath));
        assert(WimStageAcceptRecord(&Policy, 12, WimStageDirectoryPath));
        assert(WimStageAcceptRecord(&Policy, 4, WimStageDirectoryPath));
        assert(!WimStageAcceptRecord(&Policy, 11, WimStageArchivePath));
    }

    puts("WIM staging journal policy: all seven interruption prefixes, invalid paths, record order, and terminal states passed.");
    return 0;
}

# PROJECT:    RC95-OS Setup
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Shared unattended answer parser
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
add_library(rc95unattend STATIC answer.c)
target_include_directories(rc95unattend PUBLIC ${REACTOS_SOURCE_DIR}/sdk/include)

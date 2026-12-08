// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Compare two PS4 symbol NIDs ignoring the per-binary "#<lib>#<mod>" suffix.
static inline int bb_nid_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a != '#' && *b != '#') {
        if (*a++ != *b++) return 0;
    }
    return (*a == '\0' || *a == '#') && (*b == '\0' || *b == '#');
}

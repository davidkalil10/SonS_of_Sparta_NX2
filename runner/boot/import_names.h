// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "bb_nid_eq.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

// The pinned Bloodborne 1.09 symbol map is diagnostic data from the upstream
// runtime. Keep its first-match behavior so a scoped NID is never guessed by
// its unscoped prefix or by a different library's symbol.
static inline const char *bb_switch_import_symbol(const char *nid)
{
    if (!nid) return NULL;
    static const struct { const char *nid, *symbol; } names[] = {
#include "import_names.inc"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
        if (!strcmp(nid, names[i].nid)) return names[i].symbol;
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
        if (bb_nid_eq(nid, names[i].nid)) return names[i].symbol;
    return NULL;
}

static inline void bb_switch_import_label(char *out, size_t size,
                                          const char *nid)
{
    if (!out || !size) return;
    const char *symbol = bb_switch_import_symbol(nid);
    if (symbol) snprintf(out, size, "%s (%s)", symbol, nid);
    else snprintf(out, size, "%s", nid ? nid : "<invalid import>");
}

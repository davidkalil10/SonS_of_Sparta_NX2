// SPDX-License-Identifier: GPL-2.0-or-later
// A region of the host heap kept for allocations of 1 MiB or more (GPU memory chunks, driver
// blocks, thread stacks). In the general heap, thousands of small allocations split the free space
// until a 4 MiB driver chunk finds no gap; here big allocations only meet each other, in 64 KiB
// units, first fit. Not thread-safe on its own: the caller holds a lock.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { BB_REGION_UNIT_SHIFT = 16, BB_REGION_MAX_UNITS = 65536 }; // up to 4 GiB

typedef struct {
    uint8_t *base;
    size_t units;      // the region's size in units
    size_t used;       // units handed out
    size_t hint;       // no free unit below this one
    uint64_t map[BB_REGION_MAX_UNITS / 64];  // a set bit is a unit in use
    uint32_t length[BB_REGION_MAX_UNITS];    // at an allocation's first unit: its units
} BbRegion;

static inline int bb_region_bit(const BbRegion *r, size_t i)
{
    return (int)((r->map[i >> 6] >> (i & 63)) & 1);
}

static inline void bb_region_mark(BbRegion *r, size_t start, size_t count, int on)
{
    for (size_t i = start; i < start + count; ++i) {
        const uint64_t bit = UINT64_C(1) << (i & 63);
        if (on) r->map[i >> 6] |= bit;
        else r->map[i >> 6] &= ~bit;
    }
}

static inline void bb_region_init(BbRegion *r, void *base, size_t bytes)
{
    memset(r, 0, sizeof(*r));
    r->base = (uint8_t *)base;
    r->units = bytes >> BB_REGION_UNIT_SHIFT;
    if (r->units > BB_REGION_MAX_UNITS) r->units = BB_REGION_MAX_UNITS;
}

static inline int bb_region_owns(const BbRegion *r, const void *p)
{
    return r->base && (const uint8_t *)p >= r->base &&
           (const uint8_t *)p < r->base + (r->units << BB_REGION_UNIT_SHIFT);
}

// align: a power of two (anything up to the unit size is met by every unit).
static inline void *bb_region_alloc(BbRegion *r, size_t bytes, size_t align)
{
    if (!r->base || !bytes) return NULL;
    const size_t count = (bytes + (((size_t)1) << BB_REGION_UNIT_SHIFT) - 1) >> BB_REGION_UNIT_SHIFT;
    if (count > r->units - r->used) return NULL;
    size_t step = align >> BB_REGION_UNIT_SHIFT;
    if (step == 0) step = 1;
    // Units are aligned to the unit size from the base, which itself is unit-aligned.
    const uintptr_t base = (uintptr_t)r->base;
    size_t i = r->hint;
    for (;;) {
        // Round i up so that base + i units meets align.
        if (step > 1) {
            const uintptr_t at = base + (i << BB_REGION_UNIT_SHIFT);
            const uintptr_t aligned = (at + align - 1) & ~(uintptr_t)(align - 1);
            i = (aligned - base) >> BB_REGION_UNIT_SHIFT;
        }
        if (i + count > r->units) return NULL;
        // Skip whole words in use.
        if ((i & 63) == 0 && r->map[i >> 6] == ~UINT64_C(0)) {
            i += 64;
            continue;
        }
        size_t k = 0;
        while (k < count && !bb_region_bit(r, i + k)) ++k;
        if (k == count) break;
        i += k + 1; // past the unit in use
    }
    bb_region_mark(r, i, count, 1);
    r->length[i] = (uint32_t)count;
    r->used += count;
    if (i == r->hint) r->hint = i + count;
    return r->base + (i << BB_REGION_UNIT_SHIFT);
}

// The bytes usable at p (0 if p is not an allocation's start).
static inline size_t bb_region_size(const BbRegion *r, const void *p)
{
    const size_t i = (size_t)((const uint8_t *)p - r->base) >> BB_REGION_UNIT_SHIFT;
    return (size_t)r->length[i] << BB_REGION_UNIT_SHIFT;
}

// 0 if p is not an allocation's start (left alone).
static inline int bb_region_free(BbRegion *r, void *p)
{
    const size_t offset = (size_t)((uint8_t *)p - r->base);
    if (offset & ((((size_t)1) << BB_REGION_UNIT_SHIFT) - 1)) return 0;
    const size_t i = offset >> BB_REGION_UNIT_SHIFT;
    const size_t count = r->length[i];
    if (!count) return 0;
    bb_region_mark(r, i, count, 0);
    r->length[i] = 0;
    r->used -= count;
    if (i < r->hint) r->hint = i;
    return 1;
}

// Free bytes in runs shorter than `units` (too short for a block of that size; a scan).
static inline size_t bb_region_free_in_short_runs(const BbRegion *r, size_t units)
{
    size_t total = 0, run = 0;
    for (size_t i = 0; i <= r->units; ++i) {
        if (i < r->units && !bb_region_bit(r, i)) {
            ++run;
            continue;
        }
        if (run < units) total += run;
        run = 0;
    }
    return total << BB_REGION_UNIT_SHIFT;
}

// The longest run of free units, in bytes (a scan: for reports).
static inline size_t bb_region_largest_free(const BbRegion *r)
{
    size_t best = 0, run = 0;
    for (size_t i = 0; i < r->units; ++i) {
        if (bb_region_bit(r, i)) run = 0;
        else if (++run > best) best = run;
    }
    return best << BB_REGION_UNIT_SHIFT;
}

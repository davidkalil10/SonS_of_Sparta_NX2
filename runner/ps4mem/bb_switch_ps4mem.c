// SPDX-License-Identifier: GPL-2.0-or-later
// Compact heap-backed subset of bloodborne-runtime/src/runtime_memory.c.
// The PS4 guest can only use the one writable Horizon heap view. Every
// incompatible alias or unsupported operation fails; no fake remapping.
#include "bb_nid_eq.h"
#include "bb_switch_ps4mem.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE UINT64_C(16384)
#define PS4_LIMIT (UINT64_C(1) << 40)
#define MAX_BLOCKS 4096
#define MAX_REGIONS 4096
#define INVALID ((int32_t)UINT32_C(0x80020016))
#define NO_MEMORY ((int32_t)UINT32_C(0x8002000c))
#define ACCESS ((int32_t)UINT32_C(0x8002000d))
#define NO_SPACE ((int32_t)UINT32_C(0x80020023))
#define MAP_FIXED_FLAG 0x10
#define MAP_NO_OVERWRITE 0x80

enum { REGION_RESERVED = 1, REGION_DIRECT = 2, REGION_FLEX = 3 };
_Static_assert(sizeof(BbSwitchPs4VirtualQuery) == 72,
               "PS4 virtual-query ABI layout must be 72 bytes");

typedef struct {
    uint64_t phys, bytes;
    int type, used;
} DirectBlock;

typedef struct {
    uintptr_t start, end;
    uint64_t phys;
    int kind, prot, type, used;
} Region;

struct BbSwitchPs4Mem {
    uintptr_t arena, direct_base, flex_base;
    size_t arena_bytes, low_bytes, direct_bytes, flex_bytes;
    DirectBlock *blocks;
    Region *regions;
    const Region *mapped_by_address[MAX_REGIONS];
    size_t mapped_count;
    bool mapped_order_stale;
    uint64_t generation; // bumped with every region change (bb_switch_ps4mem_query's cache)
    pthread_mutex_t lock;
    BbSwitchPs4MemLog log;
    void *context;
};

static BbSwitchPs4Mem *active_memory;
// bbgpu bridge: mapping callbacks, called with m->lock released. As the desktop runtime's
// runtime_memory_set_gpu_hooks, every direct and flexible mapping is reported; the renderer
// decides which ranges it tracks.
static BbSwitchPs4GpuHook gpu_map_hook, gpu_unmap_hook;
static void gpu_notify(BbSwitchPs4GpuHook hook, uintptr_t start, uint64_t bytes, int prot)
{
    (void)prot;
    if (hook && bytes) hook(start, bytes);
}

static bool inside(uintptr_t start, uint64_t bytes, uintptr_t base, size_t span)
{
    return bytes && start >= base && start <= UINTPTR_MAX - bytes &&
           bytes <= span && start - base <= span - bytes;
}

static bool overlap(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d)
{
    return a < d && c < b;
}

static uint64_t align_up(uint64_t n, uint64_t alignment)
{
    return (n + alignment - 1) & ~(alignment - 1);
}

static bool valid_alignment(uint64_t alignment, uint64_t max)
{
    return alignment >= PAGE && alignment <= max &&
           !(alignment & (alignment - 1));
}

static void note(BbSwitchPs4Mem *m, const char *message)
{
    if (m->log) m->log(message, m->context);
}

static int free_block(BbSwitchPs4Mem *m)
{
    for (int i = 0; i < MAX_BLOCKS; ++i)
        if (!m->blocks[i].used) return i;
    return -1;
}

static int free_region(BbSwitchPs4Mem *m)
{
    for (int i = 0; i < MAX_REGIONS; ++i)
        if (!m->regions[i].used) return i;
    return -1;
}

static bool direct_allocated(BbSwitchPs4Mem *m, uint64_t phys, uint64_t bytes)
{
    if (phys > m->direct_bytes || bytes > m->direct_bytes - phys)
        return false;
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        const DirectBlock *b = &m->blocks[i];
        if (b->used && phys >= b->phys &&
            bytes <= b->bytes && phys - b->phys <= b->bytes - bytes)
            return true;
    }
    return false;
}

static void regions_changed(BbSwitchPs4Mem *m)
{
    m->mapped_order_stale = true;
    __atomic_add_fetch(&m->generation, 1, __ATOMIC_RELEASE);
}

static int overlap_region(BbSwitchPs4Mem *m, uintptr_t start, uintptr_t end,
                          int ignore_reserved)
{
    for (int i = 0; i < MAX_REGIONS; ++i) {
        Region *r = &m->regions[i];
        if (r->used && (!ignore_reserved || r->kind != REGION_RESERVED) &&
            overlap(start, end, r->start, r->end))
            return i;
    }
    return -1;
}

static int replaceable_region(BbSwitchPs4Mem *m, uintptr_t start, uintptr_t end,
                              int flags)
{
    int existing = overlap_region(m, start, end, 0);
    if (existing < 0) return -1;
    Region *r = &m->regions[existing];
    if (r->kind == REGION_RESERVED && r->start == start && r->end == end)
        return existing;
    if (!(flags & MAP_NO_OVERWRITE) &&
        r->start == start && r->end == end &&
        overlap_region(m, start, end, 1) == existing)
        return existing;
    return -2;
}

static int32_t carve_reserved(BbSwitchPs4Mem *m, uintptr_t start, uintptr_t end)
{
    for (int i = 0; i < MAX_REGIONS; ++i) {
        Region *r = &m->regions[i];
        if (!r->used || r->kind != REGION_RESERVED || !overlap(start, end, r->start, r->end))
            continue;
        if (r->start >= start && r->end <= end) {
            r->used = 0;
        } else if (r->start < start && r->end > end) {
            const uintptr_t tail_end = r->end;
            int tail = free_region(m);
            if (tail < 0) return NO_MEMORY;
            r->end = start;
            m->regions[tail] = (Region){end, tail_end, 0, REGION_RESERVED, 0, 0, 1};
        } else if (r->start < start) {
            r->end = start;
        } else {
            r->start = end;
        }
    }
    return 0;
}

static int32_t put_region(BbSwitchPs4Mem *m, uintptr_t start, uint64_t bytes,
                          uint64_t phys, int kind, int prot, int type, int flags)
{
    if (start > UINTPTR_MAX - bytes) return INVALID;
    const uintptr_t end = start + bytes;
    int slot = replaceable_region(m, start, end, flags);
    if (slot == -2) {
        if (kind != REGION_RESERVED && overlap_region(m, start, end, 1) < 0) {
            int32_t rc = carve_reserved(m, start, end);
            if (rc) return rc;
            slot = free_region(m);
        } else {
            return NO_MEMORY;
        }
    }
    if (slot < 0) slot = free_region(m);
    if (slot < 0) return NO_MEMORY;
    regions_changed(m);
    m->regions[slot] = (Region){start, end, phys, kind, prot, type, 1};
    return 0;
}

BbSwitchPs4Mem *bb_switch_ps4mem_create_layout(uintptr_t arena,
                                               size_t arena_bytes,
                                               size_t low_bytes,
                                               size_t direct_bytes,
                                               size_t flex_bytes,
                                               BbSwitchPs4MemLog log,
                                               void *context)
{
    if (active_memory || !arena || (arena & (PAGE - 1)) ||
        (low_bytes & (PAGE - 1)) || (direct_bytes & (PAGE - 1)) ||
        (flex_bytes & (PAGE - 1)) || !low_bytes || !direct_bytes ||
        !flex_bytes || low_bytes > arena_bytes ||
        direct_bytes > arena_bytes - low_bytes ||
        flex_bytes > arena_bytes - low_bytes - direct_bytes ||
        arena > PS4_LIMIT || arena_bytes > PS4_LIMIT - arena)
        return NULL;
    BbSwitchPs4Mem *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->blocks = calloc(MAX_BLOCKS, sizeof(*m->blocks));
    m->regions = calloc(MAX_REGIONS, sizeof(*m->regions));
    if (!m->blocks || !m->regions || pthread_mutex_init(&m->lock, NULL)) {
        free(m->blocks);
        free(m->regions);
        free(m);
        return NULL;
    }
    m->arena = arena;
    m->arena_bytes = arena_bytes;
    m->low_bytes = low_bytes;
    m->direct_base = arena + low_bytes;
    m->direct_bytes = direct_bytes;
    m->flex_base = m->direct_base + direct_bytes;
    m->flex_bytes = flex_bytes;
    m->log = log;
    m->context = context;
    active_memory = m;
    if (m->log) {
        char message[192];
        snprintf(message, sizeof(message),
                 "PS4 memory compact layout: low=%zu MiB direct=%zu MiB "
                 "flexible=%zu MiB optional-extra-direct=0 MiB\n",
                 low_bytes >> 20, direct_bytes >> 20, flex_bytes >> 20);
        note(m, message);
    }
    return m;
}

BbSwitchPs4Mem *bb_switch_ps4mem_create(uintptr_t arena, size_t arena_bytes,
                                        BbSwitchPs4MemLog log, void *context)
{
    return bb_switch_ps4mem_create_layout(arena, arena_bytes,
                                          BB_PS4MEM_LOW_BYTES,
                                          BB_PS4MEM_DIRECT_BYTES,
                                          BB_PS4MEM_FLEX_BYTES, log, context);
}

void bb_switch_ps4mem_destroy(BbSwitchPs4Mem *m)
{
    if (!m) return;
    if (active_memory == m) active_memory = NULL;
    pthread_mutex_destroy(&m->lock);
    free(m->regions);
    free(m->blocks);
    free(m);
}

static uint64_t direct_size(void)
{
    return active_memory ? active_memory->direct_bytes : 0;
}

static int32_t direct_allocate(int64_t low, int64_t high, uint64_t size,
                               uint64_t alignment, int type, int64_t *out)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!alignment) alignment = PAGE;
    if (!out || low < 0 || high < 0 || !size || size % PAGE ||
        !valid_alignment(alignment, m->direct_bytes) ||
        type < 0 || type > 10)
        return INVALID;
    const uint64_t end = (uint64_t)high < m->direct_bytes ?
                         (uint64_t)high : m->direct_bytes;
    if ((uint64_t)low >= end || size > end - (uint64_t)low)
        return NO_SPACE;
    // The GPU sees this memory through 2 GiB import windows that cannot overlap on Switch (the
    // driver refuses a second import of the same pages). A GPU binding across a window boundary
    // has no buffer of its own (a staging copy every draw, and GPU writes to it are lost), so an
    // allocation that fits in a window is placed so as not to cross a boundary; only if that
    // finds no room is it placed anywhere.
    const uint64_t window = UINT64_C(2048) << 20;
    pthread_mutex_lock(&m->lock);
    int slot = free_block(m);
    for (int pass = 0; pass < 2 && slot >= 0; ++pass) {
        const bool avoid = pass == 0 && size <= window;
        // One larger than a window (Bloodborne's 2287 MiB GPU heap) must cross a boundary;
        // it starts on one, so the next boundary is as far into it as possible (at 2 GiB of
        // 2.23): a game fills its heap from the start, and few bindings reach that far.
        const bool window_start = pass == 0 && size > window;
        if (pass == 1 && size <= window) {
            char message[160];
            snprintf(message, sizeof(message),
                     "PS4 direct memory: no room for %llu MiB outside a GPU window boundary; it crosses one\n",
                     (unsigned long long)(size >> 20));
            note(m, message);
        }
        uint64_t at = align_up((uint64_t)low, alignment);
        while (at <= end && size <= end - at) {
            bool found = false;
            for (int i = 0; i < MAX_BLOCKS; ++i) {
                DirectBlock *b = &m->blocks[i];
                if (b->used && at < b->phys + b->bytes &&
                    b->phys < at + size) {
                    at = align_up(b->phys + b->bytes, alignment);
                    found = true;
                    break;
                }
            }
            if (!found && avoid && at / window != (at + size - 1) / window) {
                at = align_up((at / window + 1) * window, alignment);
                continue;
            }
            if (!found && window_start && at % window) {
                at = align_up((at / window + 1) * window, alignment);
                continue;
            }
            if (!found) {
                m->blocks[slot] = (DirectBlock){at, size, type, 1};
                *out = (int64_t)at;
                int used_blocks = 0, used_regions = 0;
                if (size >= (UINT64_C(1) << 20)) {
                    for (int i = 0; i < MAX_BLOCKS; ++i) used_blocks += m->blocks[i].used != 0;
                    for (int i = 0; i < MAX_REGIONS; ++i) used_regions += m->regions[i].used != 0;
                }
                pthread_mutex_unlock(&m->lock);
                if (size >= (UINT64_C(1) << 20)) {
                    char message[224];
                    snprintf(message, sizeof(message),
                             "PS4 direct memory: %llu MiB at %llu MiB (alignment %#llx, type %d, blk %d/%d, reg %d/%d)%s\n",
                             (unsigned long long)(size >> 20), (unsigned long long)(at >> 20),
                             (unsigned long long)alignment, type,
                             used_blocks, MAX_BLOCKS, used_regions, MAX_REGIONS,
                             at / window != (at + size - 1) / window ? ", across a GPU window boundary" : "");
                    note(m, message);
                }
                return 0;
            }
        }
    }
    int used_blocks = 0, used_regions = 0;
    for (int i = 0; i < MAX_BLOCKS; ++i) used_blocks += m->blocks[i].used != 0;
    for (int i = 0; i < MAX_REGIONS; ++i) used_regions += m->regions[i].used != 0;
    pthread_mutex_unlock(&m->lock);
    {
        char message[224];
        snprintf(message, sizeof(message),
                 "PS4 direct memory: FAILED NO_SPACE for %llu KiB (align %#llx, type %d, slot %d, blk %d/%d, reg %d/%d)\n",
                 (unsigned long long)(size >> 10), (unsigned long long)alignment, type,
                 slot, used_blocks, MAX_BLOCKS, used_regions, MAX_REGIONS);
        note(m, message);
    }
    return NO_SPACE;
}

static int32_t direct_map(void **out, uint64_t size, int prot, int flags,
                          int64_t physical, uint64_t alignment)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!alignment) alignment = PAGE;
    if (!out || physical < 0 || (uint64_t)physical % PAGE || !size ||
        size % PAGE || !valid_alignment(alignment, m->direct_bytes) ||
        (prot & ~0x37) || (flags & ~(MAP_FIXED_FLAG | MAP_NO_OVERWRITE)))
        return INVALID;
    pthread_mutex_lock(&m->lock);
    if (!direct_allocated(m, (uint64_t)physical, size)) {
        pthread_mutex_unlock(&m->lock);
        return INVALID;
    }
    uintptr_t address = m->direct_base + (uint64_t)physical;
    bool phys_aliased = false;
    for (int i = 0; i < MAX_REGIONS; ++i) {
        const Region *r = &m->regions[i];
        if (r->used && r->kind == REGION_DIRECT &&
            r->phys < (uint64_t)physical + size &&
            (uint64_t)physical < r->phys + (r->end - r->start)) {
            if ((flags & MAP_FIXED_FLAG) && r->start == (uintptr_t)*out &&
                r->end - r->start == size && r->phys == (uint64_t)physical)
                continue; // same-VA re-map
            phys_aliased = true;
            break;
        }
    }
    if (flags & MAP_FIXED_FLAG) {
        address = (uintptr_t)*out;
        if (phys_aliased || (address % alignment) ||
            !inside(address, size, m->direct_base, m->direct_bytes)) {
            static unsigned refuse_log_count = 0;
            const unsigned n = ++refuse_log_count;
            void *req = *out;
            pthread_mutex_unlock(&m->lock);
            if (n <= 20) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "PS4 direct-memory map refused #%u (fixed, alias=%d): out=%p base=%p size=%#llx phys=%#llx align=%#llx flags=%#x prot=%#x\n",
                         n, (int)phys_aliased, req, (void *)m->direct_base,
                         (unsigned long long)size, (unsigned long long)physical,
                         (unsigned long long)alignment, flags, prot);
                note(m, msg);
            }
            return NO_MEMORY;
        }
    } else if (phys_aliased || (address % alignment) ||
               overlap_region(m, address, address + size, 0) >= 0) {
        uintptr_t chosen = 0;
        if (!phys_aliased) {
            const uintptr_t end = m->direct_base + m->direct_bytes;
            for (uintptr_t at = align_up(m->direct_base, alignment);
                 at <= end && size <= end - at; at += alignment) {
                if (overlap_region(m, at, at + size, 0) < 0) {
                    chosen = at;
                    break;
                }
            }
        }
        if (!chosen) {
            static unsigned refuse_log_count = 0;
            const unsigned n = ++refuse_log_count;
            pthread_mutex_unlock(&m->lock);
            if (n <= 20) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "PS4 direct-memory map refused #%u (non-fixed, alias=%d): size=%#llx phys=%#llx align=%#llx flags=%#x prot=%#x\n",
                         n, (int)phys_aliased,
                         (unsigned long long)size, (unsigned long long)physical,
                         (unsigned long long)alignment, flags, prot);
                note(m, msg);
            }
            return NO_MEMORY;
        }
        address = chosen;
    }
    int type = 0;
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        DirectBlock *b = &m->blocks[i];
        if (b->used && (uint64_t)physical >= b->phys &&
            size <= b->bytes && (uint64_t)physical - b->phys <= b->bytes - size) {
            type = b->type;
            break;
        }
    }
    const int32_t result = put_region(m, address, size, (uint64_t)physical,
                                      REGION_DIRECT, prot, type, flags);
    if (!result) *out = (void *)address;
    pthread_mutex_unlock(&m->lock);
    if (!result) gpu_notify(gpu_map_hook, address, size, prot);
    return result;
}

static int32_t direct_map_named(void **out, uint64_t size, int prot, int flags,
                                int64_t physical, uint64_t alignment,
                                const char *name)
{
    (void)name;
    return direct_map(out, size, prot, flags, physical, alignment);
}

static int32_t direct_unmap(void *address, uint64_t size)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!address || ((uintptr_t)address & (PAGE - 1)) ||
        !size || (size & (PAGE - 1))) return INVALID;
    pthread_mutex_lock(&m->lock);
    int32_t result = INVALID;
    int unmapped_prot = 0;
    for (int i = 0; i < MAX_REGIONS; ++i) {
        Region *r = &m->regions[i];
        if (r->used && r->start == (uintptr_t)address &&
            r->end - r->start == size) {
            if (r->kind == REGION_FLEX) memset((void *)r->start, 0, size);
            regions_changed(m);
            unmapped_prot = r->prot;
            r->used = 0;
            result = 0;
            break;
        }
    }
    pthread_mutex_unlock(&m->lock);
    if (!result) gpu_notify(gpu_unmap_hook, (uintptr_t)address, size, unmapped_prot);
    return result;
}

static int32_t direct_release(uint64_t start, uint64_t size)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (start % PAGE || size % PAGE) return INVALID;
    if (!size) return 0;
    pthread_mutex_lock(&m->lock);
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        DirectBlock *b = &m->blocks[i];
        if (!b->used || b->phys != start || b->bytes != size) continue;
        uintptr_t unmap_starts[32];
        uint64_t unmap_sizes[32];
        int unmap_count = 0;
        for (int j = 0; j < MAX_REGIONS; ++j) {
            Region *r = &m->regions[j];
            if (r->used && r->kind == REGION_DIRECT &&
                r->phys < start + size && start < r->phys + (r->end - r->start)) {
                const uint64_t rsize = r->end - r->start;
                memset((void *)r->start, 0, rsize);
                if (unmap_count < 32) {
                    unmap_starts[unmap_count] = r->start;
                    unmap_sizes[unmap_count] = rsize;
                    unmap_count++;
                }
                r->used = 0;
                regions_changed(m);
            }
        }
        b->used = 0;
        pthread_mutex_unlock(&m->lock);
        for (int k = 0; k < unmap_count; ++k)
            gpu_notify(gpu_unmap_hook, unmap_starts[k], unmap_sizes[k], 0);
        return 0;
    }
    pthread_mutex_unlock(&m->lock);
    return INVALID;
}

static int32_t map_flexible(void **inout, uint64_t size, int prot, int flags)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!inout || !size || size % PAGE ||
        (prot & ~0x37) || (flags & ~(MAP_FIXED_FLAG | MAP_NO_OVERWRITE)))
        return INVALID;
    if (size > m->flex_bytes) {
        note(m, "PS4 flexible-memory compact span exhausted (384 MiB maximum)\n");
        return NO_MEMORY;
    }
    pthread_mutex_lock(&m->lock);
    uintptr_t address = 0;
    if (flags & MAP_FIXED_FLAG) {
        address = (uintptr_t)*inout;
        if ((address & (PAGE - 1)) ||
            !inside(address, size, m->flex_base, m->flex_bytes)) {
            pthread_mutex_unlock(&m->lock);
            note(m, "PS4 flexible-memory alias refused: fixed address is outside heap flexible view\n");
            return NO_MEMORY;
        }
        if (overlap_region(m, address, address + size, 1) >= 0) {
            pthread_mutex_unlock(&m->lock);
            return NO_MEMORY;
        }
    } else {
        for (uint64_t offset = 0; offset <= m->flex_bytes - size;
             offset += PAGE) {
            uintptr_t candidate = m->flex_base + offset;
            if (overlap_region(m, candidate, candidate + size, 0) < 0) {
                address = candidate;
                break;
            }
        }
        if (!address) {
            pthread_mutex_unlock(&m->lock);
            note(m, "PS4 flexible-memory compact span exhausted (384 MiB maximum)\n");
            return NO_MEMORY;
        }
    }
    int32_t result = put_region(m, address, size, 0,
                                 REGION_FLEX, prot, 0, flags);
    if (!result) {
        memset((void *)address, 0, size);
        *inout = (void *)address;
    }
    pthread_mutex_unlock(&m->lock);
    if (!result) gpu_notify(gpu_map_hook, address, size, prot);
    return result;
}

static int32_t map_flexible_named(void **inout, uint64_t size, int prot,
                                  int flags, const char *name)
{
    (void)name;
    return map_flexible(inout, size, prot, flags);
}

static int32_t reserve_range(void **inout, uint64_t size, int flags,
                             uint64_t alignment)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!alignment) alignment = PAGE;
    if (!inout || !size || size % PAGE ||
        !valid_alignment(alignment, m->direct_bytes) ||
        (flags & ~MAP_FIXED_FLAG))
        return INVALID;
    pthread_mutex_lock(&m->lock);
    uintptr_t address = 0;
    if (flags & MAP_FIXED_FLAG) {
        address = (uintptr_t)*inout;
        if (address % alignment ||
            !inside(address, size, m->direct_base,
                    m->direct_bytes + m->flex_bytes) ||
            overlap_region(m, address, address + size, 0) >= 0) {
            pthread_mutex_unlock(&m->lock);
            return NO_MEMORY;
        }
    } else {
        const uintptr_t end = m->direct_base + m->direct_bytes + m->flex_bytes;
        for (uintptr_t at = align_up(m->direct_base, alignment);
             at <= end && size <= end - at; at += alignment) {
            if (overlap_region(m, at, at + size, 0) < 0) {
                address = at;
                break;
            }
        }
        if (!address) {
            pthread_mutex_unlock(&m->lock);
            return NO_MEMORY;
        }
    }
    const int32_t result = put_region(m, address, size, 0,
                                      REGION_RESERVED, 0, 0, flags);
    if (!result) *inout = (void *)address;
    static unsigned reserve_log_count = 0;
    const unsigned rn = ++reserve_log_count;
    pthread_mutex_unlock(&m->lock);
    if (rn <= 20) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "PS4 reserve_range #%u: res=%d addr=%p size=%#llx align=%#llx flags=%#x\n",
                 rn, result, (void *)address, (unsigned long long)size,
                 (unsigned long long)alignment, flags);
        note(m, msg);
    }
    return result;
}

static int compare_region_start(const void *a, const void *b)
{
    uintptr_t left = (*(const Region *const *)a)->start;
    uintptr_t right = (*(const Region *const *)b)->start;
    return left < right ? -1 : left > right;
}

static void refresh_mapped_order(BbSwitchPs4Mem *m)
{
    if (m->mapped_order_stale) {
        m->mapped_count = 0;
        for (size_t i = 0; i < MAX_REGIONS; ++i) {
            const Region *r = &m->regions[i];
            if (r->used && r->kind != REGION_RESERVED)
                m->mapped_by_address[m->mapped_count++] = r;
        }
        qsort(m->mapped_by_address, m->mapped_count, sizeof(m->mapped_by_address[0]),
              compare_region_start);
        m->mapped_order_stale = false;
    }
}

void bb_ps4mem_gpu_pin(BbSwitchPs4Mem *m)
{
    pthread_mutex_lock(&m->lock);
}

void bb_ps4mem_gpu_unpin(BbSwitchPs4Mem *m)
{
    pthread_mutex_unlock(&m->lock);
}

void *bb_ps4mem_gpu_span_pinned(BbSwitchPs4Mem *m, uintptr_t address,
                                size_t bytes, unsigned access)
{
    if (!m || !access || (access & ~3u) || !inside(address, bytes, m->arena, m->arena_bytes))
        return NULL;
    refresh_mapped_order(m);
    const uintptr_t end = address + bytes;
    uintptr_t next = address;
    for (size_t i = 0; i < m->mapped_count; ++i) {
        const Region *r = m->mapped_by_address[i];
        if (r->end <= next) continue;
        if (r->start > next ||
            ((access & 1) && !(r->prot & 0x11)) ||
            ((access & 2) && !(r->prot & 0x22))) return NULL;
        if (r->end >= end) return (void *)address;
        next = r->end;
    }
    return NULL;
}

static int32_t query_protection(const void *address, void **start, void **end,
                                uint32_t *protection)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if ((start && !inside((uintptr_t)start, sizeof(*start), m->arena, m->arena_bytes)) ||
        (end && !inside((uintptr_t)end, sizeof(*end), m->arena, m->arena_bytes)) ||
        (protection && !inside((uintptr_t)protection, sizeof(*protection), m->arena, m->arena_bytes)))
        return (int32_t)UINT32_C(0x8002000e); // EFAULT

    pthread_mutex_lock(&m->lock);
    refresh_mapped_order(m);

    const Region *const *mapped = m->mapped_by_address;
    uintptr_t at = (uintptr_t)address;
    int32_t result = ACCESS;
    for (size_t i = 0; i < m->mapped_count; ++i) {
        if (at < mapped[i]->start) break;
        if (at >= mapped[i]->end) continue;
        uint32_t prot = (uint32_t)mapped[i]->prot;
        size_t first = i, last = i;
        while (first && mapped[first-1]->end == mapped[first]->start &&
               mapped[first-1]->prot == mapped[i]->prot) --first;
        while (last + 1 < m->mapped_count && mapped[last]->end == mapped[last+1]->start &&
               mapped[last+1]->prot == mapped[i]->prot) ++last;
        if (start) memcpy(start, &mapped[first]->start, sizeof(*start));
        if (end) memcpy(end, &mapped[last]->end, sizeof(*end));
        if (protection) memcpy(protection, &prot, sizeof(*protection));
        result = 0;
        break;
    }
    pthread_mutex_unlock(&m->lock);
    return result;
}

static int32_t virtual_query(const void *address, int flags,
                             BbSwitchPs4VirtualQuery *info, uint64_t info_size)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    if (!info || info_size != sizeof(*info)) return INVALID;
    pthread_mutex_lock(&m->lock);
    const Region *chosen = NULL;
    for (int i = 0; i < MAX_REGIONS; ++i) {
        Region *r = &m->regions[i];
        if (!r->used) continue;
        if ((uintptr_t)address >= r->start && (uintptr_t)address < r->end) {
            chosen = r;
            break;
        }
        if ((flags & 1) && r->start > (uintptr_t)address &&
            (!chosen || r->start < chosen->start))
            chosen = r;
    }
    if (!chosen) {
        pthread_mutex_unlock(&m->lock);
        return ACCESS;
    }
    memset(info, 0, sizeof(*info));
    info->start = chosen->start;
    info->end = chosen->end;
    info->offset = chosen->kind == REGION_DIRECT ? chosen->phys : 0;
    info->protection = chosen->prot;
    info->memory_type = chosen->type;
    info->flags = (chosen->kind == REGION_FLEX ? 1u : 0) |
                  (chosen->kind == REGION_DIRECT ? 2u : 0) |
                  (chosen->kind != REGION_RESERVED ? 16u : 0);
    const char *name = chosen->kind == REGION_RESERVED ? "reserved" :
                       chosen->kind == REGION_DIRECT ? "direct" : "flexible";
    memcpy(info->name, name, strlen(name) + 1);
    pthread_mutex_unlock(&m->lock);
    return 0;
}

static int32_t direct_memory_type(uint64_t phys, int *type,
                                   void **start, void **end)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m) return NO_MEMORY;
    pthread_mutex_lock(&m->lock);
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        DirectBlock *b = &m->blocks[i];
        if (b->used && phys >= b->phys && phys - b->phys < b->bytes) {
            if (type) *type = b->type;
            if (start) *start = (void *)(uintptr_t)b->phys;
            if (end) *end = (void *)(uintptr_t)(b->phys + b->bytes);
            pthread_mutex_unlock(&m->lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&m->lock);
    return ACCESS;
}

// The renderer asks this for every guest write it notes (runtime_memory_note_write); the last
// few answers are kept per thread until a region changes. 16: the draw recording thread binds
// buffers from many mappings, and a miss scans the table.
enum { QUERY_CACHE = 16 };
static _Thread_local struct {
    const BbSwitchPs4Mem *m;
    uint64_t generation;
    unsigned next;
    BbSwitchPs4VirtualQuery q[QUERY_CACHE];
} recent;

int bb_switch_ps4mem_query(BbSwitchPs4Mem *m, uintptr_t address, BbSwitchPs4VirtualQuery *out)
{
    if (!m || !out) return -1;
    if (recent.m == m && recent.generation == __atomic_load_n(&m->generation, __ATOMIC_ACQUIRE))
        for (int i = 0; i < QUERY_CACHE; ++i)
            if (address >= recent.q[i].start && address < recent.q[i].end) {
                *out = recent.q[i];
                return 0;
            }
    pthread_mutex_lock(&m->lock);
    if (recent.m != m || recent.generation != m->generation) {
        memset(&recent, 0, sizeof(recent));
        recent.m = m;
        recent.generation = m->generation;
    }
    int found = -1;
    for (int i = 0; i < MAX_REGIONS; ++i) {
        const Region *r = &m->regions[i];
        if (!r->used || address < r->start || address >= r->end) continue;
        memset(out, 0, sizeof(*out));
        out->start = r->start;
        out->end = r->end;
        out->offset = r->kind == REGION_DIRECT ? r->phys : 0;
        out->protection = r->prot;
        out->memory_type = r->type;
        out->flags = (r->kind == REGION_FLEX ? 1u : 0) | (r->kind == REGION_DIRECT ? 2u : 0) |
                     (r->kind != REGION_RESERVED ? 16u : 0);
        recent.q[recent.next++ % QUERY_CACHE] = *out;
        found = 0;
        break;
    }
    pthread_mutex_unlock(&m->lock);
    return found;
}

uintptr_t bb_switch_ps4mem_direct_base(BbSwitchPs4Mem *m)
{
    return m ? m->direct_base : 0;
}

int bb_switch_ps4mem_pool(BbSwitchPs4Mem *m, uintptr_t *base, uint64_t *bytes)
{
    if (!m || !base || !bytes || m->flex_base != m->direct_base + m->direct_bytes) return -1;
    *base = m->direct_base;
    *bytes = (uint64_t)m->direct_bytes + m->flex_bytes;
    return 0;
}

void bb_switch_ps4mem_set_gpu_hooks(BbSwitchPs4Mem *m, BbSwitchPs4GpuHook map,
                                    BbSwitchPs4GpuHook unmap)
{
    if (!m) return;
    gpu_map_hook = map;
    gpu_unmap_hook = unmap;
    if (!map) return;
    // Replay GPU-visible mappings made before the renderer started (snapshot, then call).
    uintptr_t (*spans)[2] = calloc(MAX_REGIONS, sizeof(*spans));
    if (!spans) return;
    int count = 0;
    pthread_mutex_lock(&m->lock);
    for (int i = 0; i < MAX_REGIONS; ++i) {
        const Region *r = &m->regions[i];
        if (r->used && r->kind != REGION_RESERVED) {
            spans[count][0] = r->start;
            spans[count][1] = r->end - r->start;
            ++count;
        }
    }
    pthread_mutex_unlock(&m->lock);
    for (int i = 0; i < count; ++i) map(spans[i][0], spans[i][1]);
    free(spans);
}

static int32_t direct_allocate_main(uint64_t size, uint64_t alignment,
                                    int32_t memory_type, int64_t *out_addr)
{
    return direct_allocate(0, (int64_t)direct_size(), size, alignment, memory_type, out_addr);
}

static int32_t set_virtual_range_name(void *addr, size_t len, const char *name)
{
    (void)addr; (void)len; (void)name;
    return 0;
}

typedef struct {
    int64_t start;
    int64_t end;
    int32_t memory_type;
    int32_t pad;
} DirectMemoryQueryInfo;

static int32_t direct_memory_query(int64_t offset, int flags, DirectMemoryQueryInfo *info,
                                   size_t info_size)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m || !info || info_size < 20 || offset < 0) return INVALID;
    pthread_mutex_lock(&m->lock);
    const DirectBlock *best = NULL;
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        const DirectBlock *b = &m->blocks[i];
        if (!b->used) continue;
        if (flags & 1) {
            if (b->phys + b->bytes > (uint64_t)offset) {
                if (!best || b->phys < best->phys) best = b;
            }
        } else {
            if ((uint64_t)offset >= b->phys && (uint64_t)offset < b->phys + b->bytes) {
                best = b;
                break;
            }
        }
    }
    if (!best) {
        pthread_mutex_unlock(&m->lock);
        return (int32_t)0x8002000du; // SCE_KERNEL_ERROR_EACCES (not found)
    }
    info->start = (int64_t)best->phys;
    info->end = (int64_t)(best->phys + best->bytes);
    info->memory_type = best->type;
    if (info_size >= 24) info->pad = 0;
    pthread_mutex_unlock(&m->lock);
    return 0;
}

static int32_t avail_flex_size(size_t *out)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m || !out) return INVALID;
    pthread_mutex_lock(&m->lock);
    uint64_t used = 0;
    for (int i = 0; i < MAX_REGIONS; ++i)
        if (m->regions[i].used && m->regions[i].kind == REGION_FLEX)
            used += m->regions[i].end - m->regions[i].start;
    *out = used < m->flex_bytes ? (size_t)(m->flex_bytes - used) : 0;
    pthread_mutex_unlock(&m->lock);
    return 0;
}

static int32_t configured_flex_size(size_t *out)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m || !out) return INVALID;
    *out = (size_t)m->flex_bytes;
    return 0;
}

static int32_t avail_direct_size(int64_t search_start, int64_t search_end, size_t alignment,
                                 int64_t *out_start, size_t *out_size)
{
    BbSwitchPs4Mem *m = active_memory;
    if (!m || !out_start || !out_size) return INVALID;
    (void)alignment;
    pthread_mutex_lock(&m->lock);
    uint64_t highest = (uint64_t)(search_start > 0 ? search_start : 0);
    for (int i = 0; i < MAX_BLOCKS; ++i) {
        if (m->blocks[i].used && m->blocks[i].phys + m->blocks[i].bytes > highest)
            highest = m->blocks[i].phys + m->blocks[i].bytes;
    }
    uint64_t limit = (uint64_t)(search_end > 0 && (uint64_t)search_end <= m->direct_bytes
                                ? search_end : (int64_t)m->direct_bytes);
    *out_start = (int64_t)highest;
    *out_size = highest < limit ? (size_t)(limit - highest) : 0;
    pthread_mutex_unlock(&m->lock);
    return 0;
}

static int32_t posix_msync_noop(void *addr, size_t len, int flags)
{
    (void)addr; (void)len; (void)flags;
    return 0;
}

__attribute__((weak))
extern int64_t bb_switch_file_pread(int fd, void *buffer, uint64_t bytes, int64_t offset);

static void *posix_mmap(void *addr, uint64_t length, int prot, int flags,
                        int fd, int64_t offset)
{
    if (!length) return (void *)-1;
    const uint64_t aligned = align_up(length, PAGE);
    void *out = (flags & MAP_FIXED_FLAG) ? addr : NULL;
    const int map_flags = (flags & MAP_FIXED_FLAG) ? MAP_FIXED_FLAG : 0;
    const int map_prot = (prot & 0x37) ? (prot & 0x37) : 3;
    if (map_flexible(&out, aligned, map_prot, map_flags) != 0)
        return (void *)-1;
    if (fd >= 0 && !(flags & 0x1000)) { /* file-backed (not MAP_ANON) */
        if (!bb_switch_file_pread) {
            direct_unmap(out, aligned);
            return (void *)-1;
        }
        uint64_t done = 0;
        while (done < length) {
            int64_t got = bb_switch_file_pread(fd, (uint8_t *)out + done,
                                               length - done, offset + (int64_t)done);
            if (got < 0) {
                direct_unmap(out, aligned);
                return (void *)-1;
            }
            if (got == 0) break;
            done += (uint64_t)got;
        }
    }
    return out;
}

static int32_t posix_munmap(void *addr, uint64_t length)
{
    if (!addr || !length) return -1;
    const uint64_t aligned = align_up(length, PAGE);
    return direct_unmap(addr, aligned) == 0 ? 0 : -1;
}

uintptr_t bb_switch_ps4mem_resolve(const char *nid, int is_data, void *context)
{
    if (!nid || is_data || !context || context != active_memory) return 0;
#define NID(key, target) if (bb_nid_eq(nid, key)) return (uintptr_t)(target)
    NID("pO96TwzOm5E#p#J", direct_size);
    NID("rTXw65xmLIA#p#J", direct_allocate);
    NID("L-Q3LEjIbgA#p#J", direct_map);
    NID("NcaWUxfMNIQ#p#J", direct_map_named);
    NID("B+vc2AO2Zrc#p#J", direct_allocate_main);
    NID("MBuItvba6z8#p#J", direct_release);
    NID("hwVSPCmp5tM#p#J", direct_release);
    NID("DGMG3JshrZU#p#J", set_virtual_range_name);
    NID("BHouLQzh0X0#p#J", direct_memory_query);
    NID("aNz11fnnzi4#p#J", avail_flex_size);
    NID("n1-v6FgU7MQ#p#J", configured_flex_size);
    NID("C0f7TJcbfac#p#J", avail_direct_size);
    NID("tZY4+SZNFhA#p#J", posix_msync_noop);
    NID("BPE9s9vQQXo#p#J", posix_mmap);
    NID("UqDGjXA5yUM#p#J", posix_munmap);
    NID("mmap", posix_mmap);
    NID("munmap", posix_munmap);
    NID("cQke9UuBQOk#p#J", direct_unmap);
    NID("IWIBBdTHit4#p#J", map_flexible);
    NID("mL8NDH86iQI#p#J", map_flexible_named);
    NID("teiItL2boFw#p#J", direct_unmap);
    NID("7oxv3PPCumo#p#J", reserve_range);
    NID("rVjRvHJ0X6c#p#J", virtual_query);
    NID("WFcfL2lzido#p#J", query_protection);
    NID("BC+OG5m9+bw#p#J", direct_memory_type);
    NID("sceKernelGetDirectMemorySize", direct_size);
    NID("sceKernelAllocateDirectMemory", direct_allocate);
    NID("sceKernelMapDirectMemory", direct_map);
    NID("sceKernelMapNamedDirectMemory", direct_map_named);
    NID("sceKernelReleaseDirectMemory", direct_release);
    NID("sceKernelMunmap", direct_unmap);
    NID("sceKernelMapFlexibleMemory", map_flexible);
    NID("sceKernelMapNamedFlexibleMemory", map_flexible_named);
    NID("sceKernelReleaseFlexibleMemory", direct_unmap);
    NID("sceKernelReserveVirtualRange", reserve_range);
    NID("sceKernelVirtualQuery", virtual_query);
    NID("sceKernelQueryMemoryProtection", query_protection);
    NID("sceKernelGetDirectMemoryType", direct_memory_type);
#undef NID
    return 0;
}

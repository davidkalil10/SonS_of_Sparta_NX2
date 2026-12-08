// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <thread>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>
#include "video_core/renderer_vulkan/vk_breadcrumbs.h"
#include "video_core/renderer_vulkan/vk_instance.h"

extern "C" int runtime_memory_vma_info(uintptr_t address, int* prot, int* type, uintptr_t* end);

#include <vk_mem_alloc.h>

namespace Vulkan::Breadcrumbs {

namespace {

constexpr u32 MaxStreams = 16;
constexpr u32 StreamStride = 64; // bytes of the marker buffer per stream (a cache line)
constexpr u64 RingSize = 1u << 15;
constexpr u32 ArgSlots = 4096;                     // indirect dispatch arguments, 16 bytes each
constexpr u64 ArgsOffset = MaxStreams * StreamStride; // where they start in the buffer

struct Entry {
    u64 id;
    Crumb crumb;
};

struct Stream {
    const char* name = nullptr;
    std::atomic<u64> next{1};
    std::unique_ptr<Entry[]> ring;
};

std::array<Stream, MaxStreams> streams;
std::atomic<u32> num_streams{0};
bool enabled = false;
/// bbport-switch: the GPU writes the markers (VK_AMD_buffer_marker). Without them (NVK) the
/// commands are still noted, and a device lost prints the last ones and the submissions they were
/// in: with NVK_DEBUG=push_sync the submission that fails is the one that faulted.
bool markers_ok = false;
struct SubmitNote {
    u64 last_id; ///< the stream's last noted command when the submission went to the queue
    u64 tick;
};
// 4096: with one submission per command a smaller ring loses the failing one.
constexpr u32 SubmitNotes = 4096;
std::array<std::array<SubmitNote, SubmitNotes>, MaxStreams> submit_notes{};
std::array<std::atomic<u32>, MaxStreams> submit_count{};
std::array<const std::atomic<u64>*, MaxStreams> progress{}; // SetProgress
// Reports in progress; the exit hooks (bb_switch_bbgpu.c) wait for them, since printing one
// takes a few ms a line and other threads could end the process meanwhile.
std::atomic<int> report_busy{0};
std::atomic_flag device_reported = ATOMIC_FLAG_INIT;
// Descriptions of what commands bound (crash hunt only), by command id, stream 0.
constexpr u64 Descriptions = 4096;
struct Description {
    u64 id = 0;
    std::string text;
};
std::mutex descriptions_mutex;
std::array<Description, Descriptions> descriptions{};
thread_local std::string pending_description;
std::once_flag init_once;
vk::Buffer marker_buffer{};
VmaAllocation marker_allocation{};
volatile u32* markers = nullptr;
volatile u32* args = nullptr;
std::atomic<u32> next_args_slot{0};
/// What each argument slot was last used for.
struct ArgsNote {
    u64 id;
    u32 stream;
    u64 hash;
};
std::array<ArgsNote, ArgSlots> args_notes{};

void Init(const Instance& instance) {
    // Off unless BB_BREADCRUMBS=1 (crash hunts only).
    const char* env = std::getenv("BB_BREADCRUMBS");
    if (!(env && env[0] == '1')) {
        return;
    }
    if (!instance.IsBufferMarkerSupported()) {
        std::printf("GPU breadcrumbs: VK_AMD_buffer_marker unavailable: the commands are noted "
                    "and a device lost prints the last ones (BB_BREADCRUMBS=1)\n");
        enabled = true; // notes only
        return;
    }
    const VkBufferCreateInfo buffer_ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = ArgsOffset + ArgSlots * 16,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    const VmaAllocationCreateInfo alloc_ci = {
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
        .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
    };
    VkBuffer buffer{};
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &alloc_ci, &buffer,
                        &marker_allocation, &info) != VK_SUCCESS ||
        !info.pMappedData) {
        std::printf("GPU breadcrumbs: no host-visible buffer, GPU hangs will not be located\n");
        return;
    }
    marker_buffer = vk::Buffer{buffer};
    markers = static_cast<volatile u32*>(info.pMappedData);
    for (u32 i = 0; i < (ArgsOffset + ArgSlots * 16) / sizeof(u32); ++i) {
        markers[i] = 0;
    }
    args = markers + ArgsOffset / sizeof(u32);
    enabled = true;
    markers_ok = true;
}

/// Guest memory that may be gone by now: read only where the runtime has it mapped (its direct
/// memory is a GPU driver mapping, which process_vm_readv cannot read).
size_t ReadGuest(u64 address, void* out, size_t size) {
    int prot = 0, type = 0;
    uintptr_t end = 0;
    if (!address || !runtime_memory_vma_info(address, &prot, &type, &end) || end <= address) {
        return 0;
    }
    size = std::min<size_t>(size, end - address);
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return size;
}

const char* KindName(Kind kind) {
    switch (kind) {
    case Kind::Pass:
        return "pass";
    case Kind::Draw:
        return "draw";
    case Kind::DrawIndexed:
        return "indexed draw";
    case Kind::DrawIndirect:
        return "indirect draw";
    case Kind::Dispatch:
        return "dispatch";
    case Kind::DispatchIndirect:
        return "indirect dispatch";
    }
    return "?";
}

/// The texture a tiling pass or an upload copy is for (packed in program[] and hash[1]).
void PrintTexture(const Crumb& c) {
    const u64 d = c.program[1];
    std::printf(": texture at %#llx, %llu bytes, %ux%u, %u bits, tile mode %u, %u mips, %u layers",
                (unsigned long long)c.program[0], (unsigned long long)c.hash[1], u32(d >> 48),
                u32((d >> 32) & 0xffff), u32((d >> 24) & 0xff), u32((d >> 16) & 0xff),
                u32((d >> 8) & 0xff), u32(d & 0xff));
}

void PrintEntry(const Stream& stream, u64 id, const char* label) {
    const Entry& entry = stream.ring[id & (RingSize - 1)];
    if (entry.id != id) {
        std::printf("    #%llu %s: no longer kept\n", (unsigned long long)id, label);
        return;
    }
    const Crumb& c = entry.crumb;
    std::printf("    #%llu %s: %s", (unsigned long long)id, label, KindName(c.kind));
    switch (c.kind) {
    case Kind::Pass:
        std::printf(" %s", c.name ? c.name : "?");
        if (c.name && c.program[0]) { // a texture upload copy (vk_runtime.cpp, crash hunt)
            if (c.count[2]) { // one region of the upload
                std::printf(", region %u of %u (mip %u)", c.count[0], c.count[2], c.count[1]);
            } else {
                std::printf(", %u region(s)", c.count[0]);
            }
            PrintTexture(c);
        }
        break;
    case Kind::Draw:
    case Kind::DrawIndexed:
        std::printf(" vs %016llx ps %016llx, %u %s x %u instances", (unsigned long long)c.hash[0],
                    (unsigned long long)c.hash[1], c.count[0],
                    c.kind == Kind::Draw ? "vertices" : "indices", c.count[1]);
        break;
    case Kind::DrawIndirect: {
        std::printf(" vs %016llx ps %016llx, up to %u draws, stride %u, arguments at %#llx",
                    (unsigned long long)c.hash[0], (unsigned long long)c.hash[1], c.count[0],
                    c.count[1], (unsigned long long)c.address);
        u32 now[5]{};
        if (ReadGuest(c.address, now, sizeof(now)) == sizeof(now)) {
            std::printf(" (guest memory now %u %u %u %u %u)", now[0], now[1], now[2], now[3], now[4]);
        }
        break;
    }
    case Kind::Dispatch:
        std::printf(" cs %016llx, %ux%ux%u groups", (unsigned long long)c.hash[0], c.count[0],
                    c.count[1], c.count[2]);
        // Our tiling passes name their texture (tile_manager.cpp).
        if (c.name && c.program[0]) {
            std::printf(", %s", c.name);
            PrintTexture(c);
        }
        break;
    case Kind::DispatchIndirect: {
        std::printf(" cs %016llx, arguments at %#llx", (unsigned long long)c.hash[0],
                    (unsigned long long)c.address);
        if (c.args_slot < ArgSlots) {
            const volatile u32* read = args + c.args_slot * 4;
            std::printf(" (the GPU read %ux%ux%u groups)", read[0], read[1], read[2]);
        }
        std::printf(c.count[0] ? ", in place" : ", a copy");
        u32 now[3]{};
        if (ReadGuest(c.address, now, sizeof(now)) == sizeof(now)) {
            std::printf(" (guest memory now %ux%ux%u)", now[0], now[1], now[2]);
        }
        break;
    }
    }
    for (u32 i = 0; i < 2; ++i) {
        if (c.program[i]) {
            std::printf(", code %#llx", (unsigned long long)c.program[i]);
        }
    }
    std::printf("\n");
    // What it bound (crash hunt).
    if (&stream == &streams[0]) {
        std::scoped_lock lock{descriptions_mutex};
        const Description& d = descriptions[id % Descriptions];
        if (d.id == id && !d.text.empty()) {
            std::printf("      bound:%s\n", d.text.c_str());
        }
    }
}

/// The guest code of the shaders of the stuck command, for disassembly (up to 64 KiB each:
/// the program and what follows, its OrbShdr header among it).
void DumpPrograms(const Stream& stream, u64 id) {
    const Entry& entry = stream.ring[id & (RingSize - 1)];
    if (entry.id != id) {
        return;
    }
    const char* dir = access("out", W_OK) == 0 ? "out/" : "";
    for (u32 i = 0; i < 2; ++i) {
        const u64 program = entry.crumb.program[i];
        if (!program) {
            continue;
        }
        std::array<u8, 64 * 1024> code{};
        size_t size = 0;
        // Page by page: the read stops at the first page that is not mapped.
        while (size < code.size()) {
            const size_t chunk = std::min<size_t>(4096 - ((program + size) & 4095), code.size() - size);
            const size_t read = ReadGuest(program + size, code.data() + size, chunk);
            size += read;
            if (read != chunk) {
                break;
            }
        }
        char path[256];
        std::snprintf(path, sizeof(path), "%shang_shader_%016llx.bin", dir,
                      (unsigned long long)entry.crumb.hash[i]);
        if (FILE* file = std::fopen(path, "wb")) {
            std::fwrite(code.data(), 1, size, file);
            std::fclose(file);
            std::printf("    shader %016llx code (%zu bytes from %#llx) saved to %s\n",
                        (unsigned long long)entry.crumb.hash[i], size,
                        (unsigned long long)program, path);
        }
    }
}

} // Anonymous namespace

u32 NewStream(const Instance& instance, const char* name) {
    std::call_once(init_once, [&] { Init(instance); });
    const u32 index = num_streams.fetch_add(1, std::memory_order_relaxed);
    if (index >= MaxStreams) {
        return MaxStreams;
    }
    streams[index].name = name;
    streams[index].ring = std::make_unique<Entry[]>(RingSize);
    return index;
}

bool Enabled() noexcept {
    return enabled;
}

bool Describing() noexcept {
    static const bool on = [] {
        const char* env = std::getenv("BB_SUBMIT_EACH");
        return env && env[0] == '1';
    }();
    return on && enabled;
}

void DescribeNext(std::string&& text) {
    pending_description = std::move(text);
}

u32 Note(u32 stream_index, const Crumb& crumb) {
    if (stream_index >= MaxStreams) {
        return 0;
    }
    Stream& stream = streams[stream_index];
    const u64 id = stream.next.fetch_add(1, std::memory_order_relaxed);
    Entry& entry = stream.ring[id & (RingSize - 1)];
    entry.crumb = crumb;
    entry.id = id;
    if (!pending_description.empty()) {
        if (stream_index == 0) {
            std::scoped_lock lock{descriptions_mutex};
            descriptions[id % Descriptions] = {id, std::move(pending_description)};
        }
        pending_description.clear();
    }
    if (crumb.args_slot < ArgSlots) {
        args_notes[crumb.args_slot] = {id, stream_index, crumb.hash[0]};
    }
    return u32(id);
}

void Mark(vk::CommandBuffer cmdbuf, u32 stream, u32 id, bool after) {
    if (!markers_ok || stream >= MaxStreams) {
        return;
    }
    cmdbuf.writeBufferMarkerAMD(vk::PipelineStageFlagBits::eBottomOfPipe, marker_buffer,
                                stream * StreamStride, id * 2 + (after ? 1 : 0));
}

u32 ArgsSlot() {
    return markers_ok ? next_args_slot.fetch_add(1, std::memory_order_relaxed) % ArgSlots : ~0u;
}

void CopyArgs(vk::CommandBuffer cmdbuf, vk::Buffer source, u64 offset, u32 slot) {
    if (!markers_ok || slot >= ArgSlots) {
        return;
    }
    cmdbuf.copyBuffer(source, marker_buffer,
                      vk::BufferCopy{offset, ArgsOffset + u64(slot) * 16, 3 * sizeof(u32)});
}

namespace {
void Report(const char* title, const char* where);
}

void ReportDeviceLost(const char* where) {
    report_busy.fetch_add(1);
    // bbport: MoltenVK logs the failed Metal command buffer and its reason from its completion
    // handler, which can run after this thread saw the lost device: give it time before the
    // caller stops the process.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (enabled && !device_reported.test_and_set()) {
        Report("at device lost", where);
    }
    report_busy.fetch_sub(1);
}

void SetProgress(u32 stream, const std::atomic<u64>* gpu_tick) {
    if (stream < MaxStreams) {
        progress[stream] = gpu_tick;
    }
}

void ReportStuck(const char* where) {
    static std::atomic_flag reported = ATOMIC_FLAG_INIT;
    if (enabled && !reported.test_and_set()) {
        Report("while the GPU makes no progress", where);
    }
}

namespace {
/// Without markers: per stream the last submissions (their last command) and the last commands.
void ReportNotes(const char* title, const char* where) {
    std::printf("GPU breadcrumbs %s (%s): no GPU markers on this driver; the last commands noted "
                "per stream and the submissions they went in (with push_sync the failing one is "
                "the newest)\n", title, where);
    const u32 count = std::min(num_streams.load(), MaxStreams);
    for (u32 s = 0; s < count; ++s) {
        const Stream& stream = streams[s];
        const u64 last = stream.next.load() - 1;
        const u32 n = submit_count[s].load();
        std::printf("  stream %u (%s): %llu commands noted, %u submissions\n", s, stream.name,
                    (unsigned long long)last, n);
        if (last == 0) {
            continue;
        }
        // The GPU's progress names the oldest submission it did not finish.
        const u64 finished = progress[s] ? progress[s]->load(std::memory_order_acquire) : 0;
        if (progress[s]) {
            std::printf("    the GPU had finished tick %llu\n", (unsigned long long)finished);
        }
        // The oldest unfinished submission is searched in all those kept (4096), not only
        // the ones listed; its commands, those of the few before it and the last ones always print.
        const u32 first = n > SubmitNotes ? n - SubmitNotes : 0;
        u32 oldest = n;
        if (progress[s]) {
            for (u32 k = first; k < n; ++k) {
                if (submit_notes[s][k % SubmitNotes].tick > finished) {
                    oldest = k;
                    break;
                }
            }
        }
        const auto note = [&](u32 k) -> const SubmitNote& { return submit_notes[s][k % SubmitNotes]; };
        const u32 list_from = oldest < n ? std::max<u32>(first, oldest > 6 ? oldest - 6 : 0)
                                         : (n > 16 ? std::max<u32>(first, n - 16) : first);
        const u32 list_to = oldest < n ? std::min<u32>(n, oldest + 10) : n;
        if (list_from > first) {
            std::printf("    (%u older submissions kept, not listed)\n", list_from - first);
        }
        for (u32 k = list_from; k < list_to; ++k) {
            const SubmitNote& sub = note(k);
            const bool done = progress[s] && sub.tick <= finished;
            std::printf("    submission %u: tick %llu, commands up to #%llu%s\n", k,
                        (unsigned long long)sub.tick, (unsigned long long)sub.last_id,
                        !progress[s] ? "" : done ? ", finished"
                                         : k == oldest ? ", NOT FINISHED (the oldest: likely the failing one)"
                                                       : ", not finished");
        }
        if (list_to < n) {
            std::printf("    (%u later submissions, not finished)\n", n - list_to);
        }
        u64 shown_from = 0;
        if (oldest < n) {
            if (oldest == first && first > 0) {
                std::printf("    (the oldest kept is unfinished: an older one may be the failing one)\n");
            }
            const u64 end = note(oldest).last_id;
            const u64 own = oldest > first ? note(oldest - 1).last_id + 1 : (end > 64 ? end - 63 : 1);
            // Context: the commands of the 4 submissions before it (finished), 1024 lines at most.
            const u64 context = oldest >= first + 5 ? note(oldest - 5).last_id + 1
                                                    : (own > 32 ? own - 32 : 1);
            const u64 from = std::max<u64>(context, end > 1023 ? end - 1023 : 1);
            if (own > end) {
                std::printf("    submission %u noted no command (copies, clears and barriers only: "
                            "texture uploads after their detiling); the commands before it:\n",
                            oldest);
            } else {
                std::printf("    the commands of submission %u (#%llu-#%llu) and before it:\n",
                            oldest, (unsigned long long)own, (unsigned long long)end);
            }
            for (u64 id = from; id <= end; ++id) {
                PrintEntry(stream, id, id >= own ? "IN IT" : "before it");
            }
            shown_from = end + 1;
        }
        constexpr u64 Shown = 32;
        std::printf("    the last commands noted:\n");
        for (u64 id = std::max<u64>(last > Shown ? last - Shown + 1 : 1, shown_from); id <= last;
             ++id) {
            PrintEntry(stream, id, "noted");
        }
    }
    std::fflush(stdout);
}

void Report(const char* title, const char* where) {
    if (!markers_ok) {
        ReportNotes(title, where);
        return;
    }
    std::printf("GPU breadcrumbs %s (%s): what each command stream finished\n", title, where);
    const u32 count = std::min(num_streams.load(), MaxStreams);
    for (u32 s = 0; s < count; ++s) {
        const Stream& stream = streams[s];
        const u64 last = stream.next.load() - 1;
        const u32 marker = markers[s * StreamStride / sizeof(u32)];
        std::printf("  stream %u (%s): %llu commands noted", s, stream.name,
                    (unsigned long long)last);
        if (last == 0) {
            std::printf("\n");
            continue;
        }
        if (marker == 0) {
            std::printf(", the GPU finished none\n");
            continue;
        }
        // The marker holds the low 32 bits of 2 * id + after.
        const u64 newest = last * 2 + 1;
        const u64 value = newest - u32(u32(newest) - marker);
        const u64 id = value / 2;
        if (value & 1) {
            if (id == last) {
                std::printf(", the GPU finished all\n");
                continue;
            }
            std::printf(", the GPU finished #%llu but did not start #%llu: stuck in the work "
                        "recorded between them (copies, clears, barriers) or before it\n",
                        (unsigned long long)id, (unsigned long long)(id + 1));
            PrintEntry(stream, id, "finished");
            PrintEntry(stream, id + 1, "next");
        } else {
            std::printf(", the GPU started #%llu and did not finish it (%llu noted after it)\n",
                        (unsigned long long)id, (unsigned long long)(last - id));
            if (id > 1) {
                PrintEntry(stream, id - 1, "finished");
            }
            PrintEntry(stream, id, "STUCK");
            std::fflush(stdout);
            DumpPrograms(stream, id);
        }
        for (u64 next = id + 2; next <= std::min(last, id + 4); ++next) {
            PrintEntry(stream, next, "later");
        }
    }
    std::fflush(stdout);
}
} // Anonymous namespace


// The runner's log writer calls this at the GPU driver's first error line ("completion join
// failed", "the primary arena is poisoned"): the report then comes at once, before any thread
// stops the process.
extern "C" void bb_gpu_driver_failed(void) {
    report_busy.fetch_add(1);
    if (enabled && !device_reported.test_and_set()) {
        Report("at the GPU driver's first error", "driver message");
    }
    report_busy.fetch_sub(1);
}
extern "C" int bb_gpu_crash_report_busy(void) {
    return report_busy.load(std::memory_order_acquire);
}

u64 LastNoted(u32 stream_index) noexcept {
    return stream_index < MaxStreams ? streams[stream_index].next.load(std::memory_order_relaxed) - 1
                                     : 0;
}

void NoteSubmit(u32 stream_index, u64 tick, u64 last_id) {
    if (!enabled || stream_index >= MaxStreams) {
        return;
    }
    const u32 n = submit_count[stream_index].fetch_add(1, std::memory_order_relaxed);
    submit_notes[stream_index][n % SubmitNotes] = {last_id, tick};
}

void PrintProgress() {
    if (!markers_ok) {
        return;
    }
    std::printf("GPU breadcrumbs:");
    const u32 count = std::min(num_streams.load(), MaxStreams);
    std::array<u64, MaxStreams> finished{};
    for (u32 s = 0; s < count; ++s) {
        const u64 last = streams[s].next.load(std::memory_order_relaxed) - 1;
        if (last == 0) {
            continue;
        }
        const u32 marker = markers[s * StreamStride / sizeof(u32)];
        const u64 newest = last * 2 + 1;
        const u64 value = marker ? newest - u32(u32(newest) - marker) : 0;
        // 2n + 1: n finished; 2n: n started, n - 1 finished.
        finished[s] = value ? value / 2 - (value & 1 ? 0 : 1) : 0;
        std::printf(" stream %u (%s) %llu noted, %llu unfinished;", s, streams[s].name,
                    (unsigned long long)last, (unsigned long long)(last - finished[s]));
    }
    // The largest indirect dispatches among the last ArgSlots the GPU finished, one per shader:
    // counts that only grow from frame to frame end in a dispatch that never finishes.
    struct Largest {
        u64 hash;
        u64 groups;
        u32 dims[3];
    };
    std::array<Largest, 3> largest{};
    for (u32 slot = 0; slot < ArgSlots; ++slot) {
        const ArgsNote note = args_notes[slot];
        if (note.id == 0 || note.stream >= count || note.id > finished[note.stream]) {
            continue;
        }
        const u32 x = args[slot * 4], y = args[slot * 4 + 1], z = args[slot * 4 + 2];
        const u64 groups = u64(x) * y * z;
        auto it = std::find_if(largest.begin(), largest.end(),
                               [&](const Largest& l) { return l.hash == note.hash; });
        if (it == largest.end()) {
            it = std::min_element(largest.begin(), largest.end(),
                                  [](const Largest& a, const Largest& b) { return a.groups < b.groups; });
            if (it->groups >= groups) {
                continue;
            }
            *it = {note.hash, 0, {}};
        }
        if (groups >= it->groups) {
            *it = {note.hash, groups, {x, y, z}};
        }
    }
    std::sort(largest.begin(), largest.end(),
              [](const Largest& a, const Largest& b) { return a.groups > b.groups; });
    std::printf(" largest indirect dispatches:");
    for (const auto& l : largest) {
        if (l.groups != 0) {
            std::printf(" cs %016llx %ux%ux%u;", (unsigned long long)l.hash, l.dims[0], l.dims[1],
                        l.dims[2]);
        }
    }
    std::printf("\n");
}

} // namespace Vulkan::Breadcrumbs

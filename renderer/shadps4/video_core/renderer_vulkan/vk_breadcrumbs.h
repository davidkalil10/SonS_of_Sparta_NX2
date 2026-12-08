// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: GPU breadcrumbs, to name the command a GPU hang (ring timeout, then device lost) is
// stuck in. Each scheduler is a stream: its draws, dispatches and our own passes are numbered in
// recording order, and the GPU writes 2n before command n and 2n+1 after it into a host-visible
// buffer (VK_AMD_buffer_marker at the bottom of the pipe: written once all earlier work of the
// queue has finished). On device lost the last value says which command never finished, and the
// notes kept here say what it was. Off unless BB_BREADCRUMBS=1.
#pragma once

#include <atomic>
#include <string>

#include "common/types.h"
#include "video_core/renderer_backend/commands.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {
class Instance;
}

namespace Vulkan::Breadcrumbs {

// The render adapter's description of a command (renderer_backend/commands.h).
using Kind = VideoCore::Backend::CrumbKind;
using Crumb = VideoCore::Backend::Crumb;

/// A stream for a new scheduler (`name` a string literal); the first call creates the buffer.
u32 NewStream(const Instance& instance, const char* name);
[[nodiscard]] bool Enabled() noexcept;
/// Recording side, in command order: numbers the next command of `stream`.
u32 Note(u32 stream, const Crumb& crumb);
/// Recorded right before (`after` false) and right after the command numbered `id`.
void Mark(vk::CommandBuffer cmdbuf, u32 stream, u32 id, bool after);
/// Indirect dispatches: a slot of a host-visible buffer for the arguments the GPU reads (the
/// report and the statistics show them), ~0u when off. CopyArgs is recorded before the dispatch.
u32 ArgsSlot();
void CopyArgs(vk::CommandBuffer cmdbuf, vk::Buffer args, u64 offset, u32 slot);
/// Device lost: prints, per stream, the command the GPU did not finish and what it was.
void ReportDeviceLost(const char* where);
/// The same report, once, while the GPU has not finished submitted work for a long time (no
/// device lost yet: a reset may never come, or the waiting thread would not see it).
void ReportStuck(const char* where);
/// Frame statistics: per stream, the commands noted and how many the GPU has yet to finish.
void PrintProgress();
/// bbport-switch: a submission of `stream` is about to go to the queue with the commands
/// noted so far (`tick` its fence value): the report shows which commands were in which.
/// `last_id` is the last command noted when the submission was closed (LastNoted then):
/// asynchronous submissions go out from a recording thread after later commands were noted.
void NoteSubmit(u32 stream, u64 tick, u64 last_id);
/// the newest command noted on `stream`.
[[nodiscard]] u64 LastNoted(u32 stream) noexcept;
/// bbport-switch: where `stream`'s scheduler keeps the last tick it knows the GPU finished:
/// the report names the oldest submission not finished (without push_sync, the likely culprit)
/// and prints all its commands.
void SetProgress(u32 stream, const std::atomic<u64>* gpu_tick);
/// bbport-switch (crash hunt only: BB_SUBMIT_EACH=1): what the next command noted on this
/// thread has bound, printed with it in the report.
[[nodiscard]] bool Describing() noexcept;
void DescribeNext(std::string&& text);

/// Breadcrumbs around what is recorded on `cmdbuf` right here (not deferred) in the scope.
class Scope {
public:
    Scope(vk::CommandBuffer cmdbuf_, u32 stream_, const char* name)
        : cmdbuf{cmdbuf_}, stream{stream_} {
        if (Enabled()) {
            id = Note(stream, {.name = name});
            Mark(cmdbuf, stream, id, false);
        }
    }
    ~Scope() {
        if (id) {
            Mark(cmdbuf, stream, id, true);
        }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    vk::CommandBuffer cmdbuf;
    u32 stream;
    u32 id = 0;
};

} // namespace Vulkan::Breadcrumbs

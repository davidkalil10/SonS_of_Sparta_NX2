// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
void bb_crash_prepare(void);
void bb_crash_bind(uintptr_t target, const char *name);
void bb_crash_guest(uintptr_t image);
// Ends the sampler and the recompiler's report thread before a relaunch.
void bb_crash_stop_threads(void);
// Logs where every game thread is.
void bb_crash_report_where(void);
// Called by the renderer at every flip; frames of 50 ms or more get a "Hitch:" line.
void bb_hitch_flip(double frame_ms, const char *gpu_text);

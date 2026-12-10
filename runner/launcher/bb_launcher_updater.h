// SPDX-License-Identifier: GPL-2.0-or-later
// In-launcher GitHub Releases auto-updater (Beta / Official channels) for Sons_of_Sparta_NX2.
#pragma once

#include "bb_launcher.h"

void bb_launcher_updater_add(BbLauncher *menu, const char *config_path, const char *current_version,
                             void (*report)(const char *format, ...));
void bb_launcher_updater_tick(BbLauncher *menu);
void bb_launcher_updater_end(void);
int bb_launcher_updater_relaunch_requested(void);

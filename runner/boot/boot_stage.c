// SPDX-License-Identifier: GPL-2.0-or-later
#include "boot_stage.h"
#include "runtime_patches.h"

/* bb_config.c: `key`'s value in config.ini; 0 if it has none. */
int bb_config_get(const char *path, const char *key, char *value, size_t size);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void notify(BbSwitchBootProgress progress, void *context,
                   const char *step)
{
    if (progress)
        progress(step, context);
}

void bb_switch_boot_free(BbSwitchBootStage *stage)
{
    if (!stage)
        return;
    bb_boot_free(&stage->boot);
    free(stage->patches);
    memset(stage, 0, sizeof(*stage));
}

int bb_switch_boot_prepare(const char *game_dir, const char *patch_xml,
                           const char *settings, BbSwitchBootStage *out,
                           BbSwitchBootProgress progress, void *context,
                           char *error, size_t error_size)
{
    if (!out || !game_dir || !error || !error_size) {
        if (error && error_size)
            snprintf(error, error_size, "missing boot-stage argument");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    error[0] = '\0';

    notify(progress, context, "content profile");
    if (bb_content_profile(game_dir, 1, &out->content, error, error_size))
        goto failed;

    notify(progress, context, "executable preparation");
    if (bb_boot_prepare(game_dir, &out->boot, error, error_size))
        goto failed;

    notify(progress, context, "PS4 system module linking");
    if (bb_boot_link(game_dir, &out->boot, error, error_size))
        goto failed;

    notify(progress, context, "game patch compilation");
    /* The effect switches are start patches on Switch: motion blur, SSAO and dynamic light
     * shadows are off unless config.ini sets them, a saving where the frame is GPU-bound. */
    setenv("BB_HOT_EFFECTS", "0", 0);
    setenv("BB_EFFECT_DEFAULTS", "effect_motion_blur=0;effect_ssao=0;effect_dynamic_shadows=0", 0);
    /* The game's own texture filtering unless config.ini's anisotropy asks for more. */
    char aniso[16] = "";
    const int aniso_set = settings && bb_config_get(settings, "anisotropy", aniso, sizeof(aniso)) && atoi(aniso) > 1;
    setenv("BB_ANISO", aniso_set ? aniso : "0", 0);
    /* The player's patch files, <the folder of config.ini>/user/patches (*.xml there and in its
     * folders, shadPS4's patches/<repository>/ layout), switched on and off in patches/enabled.json
     * or by each patch's isEnabled. */
    char patches_dir[512] = "", patches_config[600] = "";
    /* config.ini patches = off turns every user patch off; each patch's own switch is kept. */
    char user_patches[16] = "";
    int patches_off = settings && bb_config_get(settings, "patches", user_patches, sizeof(user_patches)) &&
                      !strcmp(user_patches, "off");
    if (patches_off) {
        fprintf(stderr, "Patches: user/patches off (config.ini patches = off): none of them applied\n");
    }
    /* None while online play is on. */
    char online[16] = "";
    if (!patches_off && settings && bb_config_get(settings, "online", online, sizeof(online)) &&
        (!strcasecmp(online, "on") || !strcmp(online, "1"))) {
        patches_off = 1;
        fprintf(stderr, "Patches: user/patches off while online play is on: none of them applied\n");
    }
    if (settings && !patches_off) {
        const char *slash = strrchr(settings, '/');
        const size_t folder = slash ? (size_t)(slash - settings) : 0;
        if (folder && folder < sizeof(patches_dir) - 16) {
            snprintf(patches_dir, sizeof(patches_dir), "%.*s/user/patches", (int)folder, settings);
            snprintf(patches_config, sizeof(patches_config), "%s/enabled.json", patches_dir);
        }
    }
    if (patch_xml && patch_xml[0]) {
        const BbPatchOptions options = {
            .xml = patch_xml,
            .settings = settings,
            .game_dir = game_dir,
            .patches_dir = patches_dir[0] ? patches_dir : NULL,
            .patches_config = patches_config[0] ? patches_config : NULL,
            .fps = "30",
            .extra = NULL,
            .render_res = NULL,
            .app_version = "01.09",
            /* config.ini's render_res (the 3D scene's size; the UI stays at 1920x1080). The frame
             * rate comes from the hooks in bb_frame_rate.c, not these patches, so .fps stays 30. */
            .settings_render_res = 1,
        };
        if (bb_patches_build(&options, &out->patches, &out->patches_size,
                             error, error_size))
            goto failed;
    }

    notify(progress, context, "prepared image ready");
    return 0;

failed:
    bb_switch_boot_free(out);
    return -1;
}

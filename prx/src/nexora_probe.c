/* Based on GoldHEN_Plugins_Repository/plugin_src/plugin_template (GPL-3.0).
 * Modified by Manus on 2026-12-18; this probe does not implement graphical overlay rendering.
 */
#include <stdio.h>
#include <stdint.h>
#include "plugin_common.h"

attr_public const char *g_pluginName = "NEXORA PRX Probe";
attr_public const char *g_pluginDesc = "GoldHEN plugin load test; no graphical overlay";
attr_public const char *g_pluginAuth = "NEXORA";
attr_public uint32_t g_pluginVersion = 0x00000100;

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    final_printf("[%s] Loaded in the current title; this build does not draw an overlay.\n", g_pluginName);
    NotifyStatic(TEX_ICON_SYSTEM, "NEXORA PRX loaded (test only; no overlay UI)");
    return 0;
}

int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    final_printf("[%s] Unloaded.\n", g_pluginName);
    return 0;
}

s32 attr_module_hidden module_start(s64 argc, const void *args) {
    (void)argc;
    (void)args;
    return 0;
}

s32 attr_module_hidden module_stop(s64 argc, const void *args) {
    (void)argc;
    (void)args;
    return 0;
}

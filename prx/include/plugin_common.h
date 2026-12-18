/* Adapted and modified from GoldHEN_Plugins_Repository/common/plugin_common.h (GPL-3.0).
 * Modified by Manus on 2026-12-18; original source: GoldHEN team contributors.
 */
#pragma once
#include "git_ver.h"
#include <Common.h>

#define u32 uint32_t
#define s32 int32_t
#define s64 int64_t
#define TEX_ICON_SYSTEM "cxml://psnotification/tex_icon_system"
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))
#define attr_public __attribute__((visibility("default")))
#define final_printf(format, args...) klog("[NEXORA PRX] " format, ##args)

void NotifyStatic(const char *iconUri, const char *text);

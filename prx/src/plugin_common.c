/* Adapted and modified from GoldHEN_Plugins_Repository/common/plugin_common.c (GPL-3.0).
 * Modified by Manus on 2026-12-18; original source: GoldHEN team contributors.
 */
#include "plugin_common.h"
#include <string.h>

void NotifyStatic(const char *iconUri, const char *text) {
    OrbisNotificationRequest request;
    memset(&request, 0, sizeof(request));
    request.type = NotificationRequest;
    request.unk3 = 0;
    request.useIconImageUri = 1;
    request.targetId = -1;
    strncpy(request.message, text, sizeof(request.message) - 1);
    strncpy(request.iconUri, iconUri, sizeof(request.iconUri) - 1);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

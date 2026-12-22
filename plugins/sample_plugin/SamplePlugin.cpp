#include "plugin/StrataPluginAPI.h"
#include <cstdio>

namespace {

const StrataHostAPI* g_host = nullptr;
uint64_t g_hookFrames = 0;

void onPostTonemap(const StrataFrameInfo* frame, void*) {
    if (!frame) return;
    g_hookFrames++;
}

void onImGuiPanel(void*, void*) {
    // Host wraps this inside an ImGui::TreeNode; safe even without linking ImGui into the sample plugin.
    // Complex plugins can link ImGui or pass custom telemetry via host->logMessage.
    if (g_host && g_host->logMessage && g_hookFrames == 1) {
        g_host->logMessage(0, "SamplePlugin UI panel inspected");
    }
}

} // namespace

extern "C" {

STRATA_EXPORT bool strataPluginInit(const StrataHostAPI* host, StrataPluginDesc* outDesc) {
    if (!host || !outDesc) return false;
    g_host = host;

    outDesc->apiVersion = STRATA_PLUGIN_API_VERSION;
    outDesc->id = "strata.sample.telemetry";
    outDesc->name = "Sample Telemetry Hook";
    outDesc->version = "1.0.0";
    outDesc->capabilities = STRATA_CAP_RENDER_PASS | STRATA_CAP_IMGUI_PANEL;

    if (host->registerRenderHook) {
        host->registerRenderHook(STRATA_HOOK_POST_TONEMAP, onPostTonemap, nullptr);
    }
    if (host->registerImGuiPanel) {
        host->registerImGuiPanel("Sample Telemetry Stats", onImGuiPanel, nullptr);
    }
    if (host->logMessage) {
        char buf[128];
        const char* backend = host->getBackendName ? host->getBackendName(host->rhiDevice) : "Unknown";
        std::snprintf(buf, sizeof(buf), "Initialized on %s backend", backend);
        host->logMessage(0, buf);
    }
    return true;
}

STRATA_EXPORT void strataPluginShutdown(void) {
    g_host = nullptr;
    g_hookFrames = 0;
}

}


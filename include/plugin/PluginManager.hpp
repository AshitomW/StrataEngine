#pragma once

#include "plugin/StrataPluginAPI.h"
#include "rhi/RHIDevice.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct LoadedPlugin {
    std::string id;
    std::string name;
    std::string version;
    uint32_t capabilities = STRATA_CAP_NONE;
    std::filesystem::path path;
    bool enabled = true;
    void* nativeHandle = nullptr;
    StrataPluginShutdownFn shutdownFn = nullptr;
};

struct RegisteredRenderHook {
    std::string pluginId;
    StrataHookPoint point = STRATA_HOOK_PRE_COMPUTE;
    StrataRenderCallback callback = nullptr;
    void* userData = nullptr;
};

struct RegisteredImGuiPanel {
    std::string pluginId;
    std::string title;
    StrataImGuiCallback callback = nullptr;
    void* userData = nullptr;
};

struct RegisteredUpscaler {
    std::string pluginId;
    StrataUpscalerVTable vtable{};
    void* userData = nullptr;
};

struct RegisteredFrameGen {
    std::string pluginId;
    StrataFrameGenVTable vtable{};
    void* userData = nullptr;
};

class PluginManager {
public:
    explicit PluginManager(rhi::RHIDevice& device);
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    void scanAndLoad(const std::string& extraDir = "");
    bool loadPlugin(const std::filesystem::path& libraryPath);
    void unloadAll();

    void dispatchHooks(StrataHookPoint point, const StrataFrameInfo& frame);
    void drawPluginImGuiPanels();

    void registerInternalFrameGen(const std::string& id, const StrataFrameGenVTable& vtable, void* userData);
    void registerInternalUpscaler(const std::string& id, const StrataUpscalerVTable& vtable, void* userData);

    std::vector<LoadedPlugin>& getPlugins() { return m_plugins; }
    const std::vector<LoadedPlugin>& getPlugins() const { return m_plugins; }
    const std::vector<RegisteredUpscaler>& getUpscalers() const { return m_upscalers; }
    const std::vector<RegisteredFrameGen>& getFrameGenerators() const { return m_frameGenerators; }

private:
    bool isPluginEnabled(const std::string& id) const;

    static const char* hostGetBackendName(void* rhiDevice);
    static void hostRegisterRenderHook(StrataHookPoint point, StrataRenderCallback cb, void* userData);
    static void hostRegisterUpscaler(const StrataUpscalerVTable* vtable, void* userData);
    static void hostRegisterFrameGen(const StrataFrameGenVTable* vtable, void* userData);
    static void hostRegisterImGuiPanel(const char* title, StrataImGuiCallback cb, void* userData);
    static void hostLogMessage(int level, const char* msg);

private:
    rhi::RHIDevice& m_device;
    std::vector<LoadedPlugin> m_plugins;
    std::vector<RegisteredRenderHook> m_renderHooks;
    std::vector<RegisteredImGuiPanel> m_imguiPanels;
    std::vector<RegisteredUpscaler> m_upscalers;
    std::vector<RegisteredFrameGen> m_frameGenerators;

    static PluginManager* s_activeInstance;
    static std::string s_loadingPluginId;
};


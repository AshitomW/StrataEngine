#include "plugin/PluginManager.hpp"
#include "imgui.h"
#include <algorithm>
#include <iostream>

#if defined(_WIN32)
    #define NOMINMAX
    #include <windows.h>
#elif !defined(__EMSCRIPTEN__)
    #include <dlfcn.h>
#endif

PluginManager* PluginManager::s_activeInstance = nullptr;
std::string PluginManager::s_loadingPluginId;

namespace {

void* openDynamicLib(const std::filesystem::path& p) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(LoadLibraryA(p.string().c_str()));
#elif defined(__EMSCRIPTEN__)
    (void)p;
    return nullptr;
#else
    return dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void* lookupSymbol(void* handle, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#elif defined(__EMSCRIPTEN__)
    (void)handle; (void)name;
    return nullptr;
#else
    return dlsym(handle, name);
#endif
}

void closeDynamicLib(void* handle) {
    if (!handle) return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(handle));
#elif defined(__EMSCRIPTEN__)
    (void)handle;
#else
    dlclose(handle);
#endif
}

bool isPluginLibraryExt(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
#if defined(__APPLE__)
    return ext == ".dylib" || ext == ".so";
#elif defined(_WIN32)
    return ext == ".dll";
#else
    return ext == ".so";
#endif
}

} // namespace

PluginManager::PluginManager(rhi::RHIDevice& device)
    : m_device(device) {
    s_activeInstance = this;
}

PluginManager::~PluginManager() {
    unloadAll();
    if (s_activeInstance == this) {
        s_activeInstance = nullptr;
    }
}

void PluginManager::scanAndLoad(const std::string& extraDir) {
#if defined(__EMSCRIPTEN__)
    (void)extraDir;
    return;
#else
    std::vector<std::filesystem::path> dirs = {
        "plugins",
        "build/plugins",
        "../plugins",
        "../build/plugins"
    };
    if (!extraDir.empty()) {
        dirs.push_back(extraDir);
    }

    std::error_code ec;
    for (const auto& dir : dirs) {
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (isPluginLibraryExt(entry.path())) {
                loadPlugin(entry.path());
            }
        }
    }
#endif
}

bool PluginManager::loadPlugin(const std::filesystem::path& libraryPath) {
    std::error_code ec;
    std::filesystem::path canon = std::filesystem::weakly_canonical(libraryPath, ec);
    if (ec) canon = libraryPath;

    for (const auto& existing : m_plugins) {
        if (existing.path == canon) return false;
    }

    void* handle = openDynamicLib(canon);
    if (!handle) {
        return false;
    }

    auto initFn = reinterpret_cast<StrataPluginInitFn>(lookupSymbol(handle, "strataPluginInit"));
    auto shutdownFn = reinterpret_cast<StrataPluginShutdownFn>(lookupSymbol(handle, "strataPluginShutdown"));
    if (!initFn) {
        closeDynamicLib(handle);
        return false;
    }

    StrataHostAPI host{};
    host.rhiDevice = &m_device;
    host.getBackendName = &PluginManager::hostGetBackendName;
    host.registerRenderHook = &PluginManager::hostRegisterRenderHook;
    host.registerUpscaler = &PluginManager::hostRegisterUpscaler;
    host.registerFrameGen = &PluginManager::hostRegisterFrameGen;
    host.registerImGuiPanel = &PluginManager::hostRegisterImGuiPanel;
    host.logMessage = &PluginManager::hostLogMessage;

    StrataPluginDesc desc{};
    s_loadingPluginId = canon.stem().string();
    bool ok = initFn(&host, &desc);
    s_loadingPluginId.clear();

    if (!ok || desc.apiVersion != STRATA_PLUGIN_API_VERSION) {
        if (shutdownFn) shutdownFn();
        closeDynamicLib(handle);
        std::cerr << "[Plugins] Rejected plugin " << canon << " (API mismatch or init failed)" << std::endl;
        return false;
    }

    std::string pluginId = desc.id ? desc.id : canon.stem().string();
    for (const auto& existing : m_plugins) {
        if (existing.id == pluginId) {
            if (shutdownFn) shutdownFn();
            closeDynamicLib(handle);
            return false;
        }
    }

    LoadedPlugin lp;
    lp.id = pluginId;
    lp.name = desc.name ? desc.name : lp.id;
    lp.version = desc.version ? desc.version : "1.0.0";
    lp.capabilities = desc.capabilities;
    lp.path = canon;
    lp.enabled = true;
    lp.nativeHandle = handle;
    lp.shutdownFn = shutdownFn;

    for (auto& hk : m_renderHooks) {
        if (hk.pluginId == canon.stem().string()) hk.pluginId = lp.id;
    }
    for (auto& pn : m_imguiPanels) {
        if (pn.pluginId == canon.stem().string()) pn.pluginId = lp.id;
    }
    for (auto& up : m_upscalers) {
        if (up.pluginId == canon.stem().string()) up.pluginId = lp.id;
    }
    for (auto& fg : m_frameGenerators) {
        if (fg.pluginId == canon.stem().string()) fg.pluginId = lp.id;
    }

    std::cout << "[Plugins] Loaded \"" << lp.name << "\" v" << lp.version
              << " (" << lp.id << ") from " << canon.filename() << std::endl;
    m_plugins.push_back(std::move(lp));
    return true;
}

void PluginManager::unloadAll() {
    m_renderHooks.clear();
    m_imguiPanels.clear();
    m_upscalers.clear();
    m_frameGenerators.clear();

    for (auto it = m_plugins.rbegin(); it != m_plugins.rend(); ++it) {
        if (it->shutdownFn) {
            it->shutdownFn();
        }
        closeDynamicLib(it->nativeHandle);
        it->nativeHandle = nullptr;
    }
    m_plugins.clear();
}

bool PluginManager::isPluginEnabled(const std::string& id) const {
    for (const auto& p : m_plugins) {
        if (p.id == id) return p.enabled;
    }
    return true;
}

void PluginManager::dispatchHooks(StrataHookPoint point, const StrataFrameInfo& frame) {
    for (const auto& hook : m_renderHooks) {
        if (hook.point == point && hook.callback && isPluginEnabled(hook.pluginId)) {
            hook.callback(&frame, hook.userData);
        }
    }
}

void PluginManager::drawPluginImGuiPanels() {
    for (const auto& panel : m_imguiPanels) {
        if (panel.callback && isPluginEnabled(panel.pluginId)) {
            if (ImGui::TreeNode(panel.title.c_str())) {
                panel.callback(ImGui::GetCurrentContext(), panel.userData);
                ImGui::TreePop();
            }
        }
    }
}

void PluginManager::registerInternalFrameGen(const std::string& id, const StrataFrameGenVTable& vtable, void* userData) {
    RegisteredFrameGen fg;
    fg.pluginId = id;
    fg.vtable = vtable;
    fg.userData = userData;
    m_frameGenerators.push_back(std::move(fg));
}

void PluginManager::registerInternalUpscaler(const std::string& id, const StrataUpscalerVTable& vtable, void* userData) {
    RegisteredUpscaler up;
    up.pluginId = id;
    up.vtable = vtable;
    up.userData = userData;
    m_upscalers.push_back(std::move(up));
}

const char* PluginManager::hostGetBackendName(void* rhiDevice) {
    if (!rhiDevice) return "Unknown";
    return static_cast<rhi::RHIDevice*>(rhiDevice)->getBackendName();
}

void PluginManager::hostRegisterRenderHook(StrataHookPoint point, StrataRenderCallback cb, void* userData) {
    if (!s_activeInstance || !cb) return;
    s_activeInstance->m_renderHooks.push_back({s_loadingPluginId, point, cb, userData});
}

void PluginManager::hostRegisterUpscaler(const StrataUpscalerVTable* vtable, void* userData) {
    if (!s_activeInstance || !vtable) return;
    s_activeInstance->m_upscalers.push_back({s_loadingPluginId, *vtable, userData});
}

void PluginManager::hostRegisterFrameGen(const StrataFrameGenVTable* vtable, void* userData) {
    if (!s_activeInstance || !vtable) return;
    s_activeInstance->m_frameGenerators.push_back({s_loadingPluginId, *vtable, userData});
}

void PluginManager::hostRegisterImGuiPanel(const char* title, StrataImGuiCallback cb, void* userData) {
    if (!s_activeInstance || !cb) return;
    s_activeInstance->m_imguiPanels.push_back({s_loadingPluginId, title ? title : "Plugin", cb, userData});
}

void PluginManager::hostLogMessage(int level, const char* msg) {
    const char* tag = (level >= 2) ? "[PluginError]" : ((level == 1) ? "[PluginWarn]" : "[Plugin]");
    std::cout << tag << " " << (msg ? msg : "") << std::endl;
}


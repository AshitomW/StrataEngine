#include "app/Application.hpp"
#include "core/EngineConstants.hpp"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    try {
#ifdef TERRAIN_ENABLE_WEBGPU
        rhi::BackendType backend = rhi::BackendType::WebGPU;
#elif defined(TERRAIN_ENABLE_METAL)
        rhi::BackendType backend = rhi::BackendType::Metal;
#else
        rhi::BackendType backend = rhi::BackendType::Vulkan;
#endif
        bool smokeTest = false;
        bool enableRT = false;
        bool enableFG = false;
        bool playerMode = false;
        int materialRes = 0;
        std::string extraPluginDir;

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "--backend" && i + 1 < argc) {
                std::string val = argv[++i];
                if (val == "metal") {
                    backend = rhi::BackendType::Metal;
                } else if (val == "vulkan") {
                    backend = rhi::BackendType::Vulkan;
                } else if (val == "webgpu") {
                    backend = rhi::BackendType::WebGPU;
                } else {
                    std::cerr << "Unknown backend: " << val << " (expected 'metal', 'vulkan', or 'webgpu')\n";
                    return 1;
                }
            } else if (arg == "--smoke-test") {
                smokeTest = true;
            } else if (arg == "--enable-rt") {
                enableRT = true;
            } else if (arg == "--enable-fg") {
                enableFG = true;
            } else if (arg == "--player-mode") {
                playerMode = true;
            } else if (arg == "--material-res" && i + 1 < argc) {
                materialRes = std::stoi(argv[++i]);
            } else if (arg == "--plugin-dir" && i + 1 < argc) {
                extraPluginDir = argv[++i];
            }
        }

        Application app(
            EngineConstants::Window::DEFAULT_WIDTH,
            EngineConstants::Window::DEFAULT_HEIGHT,
            EngineConstants::Window::TITLE,
            backend,
            extraPluginDir
        );

        if (enableRT) {
            if (app.supportsHardwareRT()) {
                app.getConfig().rtShadowsEnabled = true;
                app.getConfig().rtWaterReflectionsEnabled = true;
                app.getConfig().rtGIEnabled = true;
                std::cout << "[CLI] Hardware Ray Tracing enabled" << std::endl;
            } else {
                std::cout << "[CLI] Hardware Ray Tracing requested but unsupported on this device; using software fallback" << std::endl;
            }
        }

        if (enableFG) {
            app.getConfig().frameGenEnabled = true;
            std::cout << "[CLI] 2x Frame Generation enabled" << std::endl;
        }

        if (materialRes == 1024 || materialRes == 2048) {
            app.getConfig().materialResolution = materialRes;
        }

        if (playerMode) {
            app.getConfig().playerMode = true;
            std::cout << "[CLI] Player Walk Mode enabled" << std::endl;
        }

        if (smokeTest) {
            return app.runSmokeTest(5);
        }

        app.run();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "\n[Fatal Error]: " << e.what() << std::endl;
        return 1;
    }
}

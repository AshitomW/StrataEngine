#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#include "rhi/metal/MetalFXPlugin.hpp"
#include "rhi/RHIDevice.hpp"

bool strataMetalFXIsAvailable(const rhi::RHIDevice& device) {
    if (device.getBackendType() != rhi::BackendType::Metal) return false;
    if (@available(macOS 13.0, *)) {
        id<MTLDevice> mtlDev = MTLCreateSystemDefaultDevice();
        return mtlDev && [MTLFXTemporalScalerDescriptor supportsDevice:mtlDev];
    }
    return false;
}

const char* strataMetalFXCapabilities(const rhi::RHIDevice& device) {
    if (device.getBackendType() != rhi::BackendType::Metal) {
        return "Unavailable (Non-Metal Backend)";
    }
    if (@available(macOS 26.0, *)) {
        id<MTLDevice> mtlDev = MTLCreateSystemDefaultDevice();
        if (mtlDev && [MTLFXFrameInterpolatorDescriptor supportsDevice:mtlDev]) {
            return "MetalFX TemporalScaler + FrameInterpolator Ready";
        }
    }
    if (@available(macOS 13.0, *)) {
        id<MTLDevice> mtlDev = MTLCreateSystemDefaultDevice();
        if (mtlDev && [MTLFXTemporalScalerDescriptor supportsDevice:mtlDev]) {
            return "MetalFX TemporalScaler Ready (FG uses Native Optical-Flow)";
        }
    }
    return "MetalFX Unsupported on GPU";
}


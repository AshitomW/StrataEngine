#pragma once

namespace rhi {
class RHIDevice;
}

bool strataMetalFXIsAvailable(const rhi::RHIDevice& device);
const char* strataMetalFXCapabilities(const rhi::RHIDevice& device);


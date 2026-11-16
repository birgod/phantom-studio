#include "PhXrGraphics.hpp"

#include <gpu/PhGpuDevice.hpp>

#include <format>

namespace {

bool isD3D12(std::string_view driver) {
#ifdef _WIN32
  return driver == "direct3d12";
#else
  (void)driver;
  return false;
#endif
}

} // namespace

const char *PhXrGraphics::extensionFor(std::string_view driver) {
  if (driver == "vulkan")
    return "XR_KHR_vulkan_enable2";
  if (isD3D12(driver))
    return "XR_KHR_D3D12_enable";
  return nullptr;
}

const char *PhXrGraphics::nameFor(std::string_view driver) {
  return isD3D12(driver) ? "Direct3D 12" : "Vulkan";
}

std::shared_ptr<PhXrGraphics> PhXrGraphics::open(XrInstance instance,
                                                 XrSystemId system,
                                                 PhGpuDevice &engine,
                                                 std::string &why) {
  const std::string driver = engine.getDriverName();
#ifdef _WIN32
  if (isD3D12(driver))
    return phXrOpenD3D12(instance, system, why);
#endif
  if (driver != "vulkan") {
    why = std::format("The engine draws with {}, which has no way to a "
                      "headset.",
                      driver.empty() ? std::string("no GPU driver") : driver);
    return nullptr;
  }
  return phXrOpenVulkan(instance, system, engine, why);
}

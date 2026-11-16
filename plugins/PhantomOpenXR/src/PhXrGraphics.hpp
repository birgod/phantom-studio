#pragma once

#include <gpu/PhGpuSharedSwapchain.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <openxr/openxr.h>

class PhGpuDevice;

// The graphics API a session hands its runtime: a device of the plugin's own on
// the headset's GPU, which is not the engine's -- SDL makes that one, and it is
// not open to the requirements a runtime has. The pictures cross the way an
// editor view's do (PhGpuSharedSwapchain): images made here, which the engine
// opens and draws into, then a copy into the runtime's image on this device. On
// one GPU, so the copy is the only cost.
//
// Which API it is follows the engine's: the engine can only open images of the
// API it draws with. Images are named by their native handle (a VkImage, an
// ID3D12Resource *), whatever the API.
class PhXrGraphics {
public:
  // A picture crossing from the engine: its images, as the engine opens them.
  struct Shared {
    std::shared_ptr<PhGpuSharedSwapchain> swapchain;
    std::vector<uint64_t> images;
  };

  virtual ~PhXrGraphics() = default;

  // The OpenXR extension the instance needs for the engine's GPU driver, or
  // null when there is none.
  static const char *extensionFor(std::string_view driver);
  // The API's name, as a person reads it.
  static const char *nameFor(std::string_view driver);
  // A device on the headset's GPU, for an instance made with extensionFor().
  // Empty, and with `why` said, when it will not do -- the headset on another
  // GPU than the engine's among them.
  static std::shared_ptr<PhXrGraphics> open(XrInstance instance,
                                            XrSystemId system,
                                            PhGpuDevice &engine,
                                            std::string &why);

  // The XrGraphicsBinding* structure a session is made with.
  virtual const void *binding() const = 0;
  // RGBA, sRGB-encoded, in the API's numbering of formats.
  virtual int64_t swapchainFormat() const = 0;
  // The runtime's images of `swapchain`.
  virtual std::vector<uint64_t> swapchainImages(XrSwapchain swapchain) = 0;

  virtual Shared makeShared(uint32_t width, uint32_t height) = 0;
  // Puts the engine's picture into the runtime's image. Done when it returns.
  virtual bool copy(uint64_t from, uint64_t to, uint32_t width,
                    uint32_t height) = 0;
};

// Each API's half of PhXrGraphics::open, in the file that has that API's
// headers: openxr_platform.h declares only what is asked of it the first time
// it is included, so the two are not included together.
std::shared_ptr<PhXrGraphics> phXrOpenVulkan(XrInstance instance,
                                             XrSystemId system,
                                             PhGpuDevice &engine,
                                             std::string &why);
#ifdef _WIN32
std::shared_ptr<PhXrGraphics>
phXrOpenD3D12(XrInstance instance, XrSystemId system, std::string &why);
#endif

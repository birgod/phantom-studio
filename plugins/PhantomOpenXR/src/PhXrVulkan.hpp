#pragma once

#define XR_USE_GRAPHICS_API_VULKAN
#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <vulkan/vulkan.h>
// openxr_platform.h goes after what it needs.
#include <PhGpuSharedSwapchain.hpp>
#include <PhGpuTexture.hpp>
#include <memory>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <string>
#include <vector>

// The Vulkan device a headset's runtime asks to be given, which is not the
// engine's: SDL makes that one, and it is not open to the requirements a
// runtime has. The pictures cross the same way an editor view's do
// (PhGpuSharedSwapchain): images here, whose memory the engine opens and draws
// into, then a copy into the runtime's image on this device. On one GPU, so the
// copy is the only cost.
class PhXrVulkan : public std::enable_shared_from_this<PhXrVulkan> {
public:
  // A picture crossing from the engine: its images, as the engine opens them.
  struct Shared {
    std::shared_ptr<PhGpuSharedSwapchain> swapchain;
    std::vector<VkImage> images;
  };

  // Empty and with `why` said when it will not do.
  static std::shared_ptr<PhXrVulkan> open(XrInstance instance,
                                          XrSystemId system, std::string &why);
  ~PhXrVulkan();

  XrGraphicsBindingVulkan2KHR binding() const;
  PhGpuAdapterId adapter() const { return _adapter; }
  std::string deviceName() const { return _deviceName; }

  Shared makeShared(uint32_t width, uint32_t height);

  // Puts the engine's picture into the runtime's image. Done when it returns.
  bool copy(VkImage from, VkImage to, uint32_t width, uint32_t height);

private:
  PhXrVulkan();
  bool load(std::string &why);
  bool makeImage(uint32_t width, uint32_t height, VkImage &image,
                 VkDeviceMemory &memory, PhGpuExternalTexture &external);

  void *_library = nullptr;
  VkInstance _instance = VK_NULL_HANDLE;
  VkPhysicalDevice _physical = VK_NULL_HANDLE;
  VkDevice _device = VK_NULL_HANDLE;
  VkQueue _queue = VK_NULL_HANDLE;
  uint32_t _queueFamily = 0;
  VkCommandPool _pool = VK_NULL_HANDLE;
  VkCommandBuffer _commands = VK_NULL_HANDLE;
  VkFence _fence = VK_NULL_HANDLE;
  PhGpuAdapterId _adapter;
  std::string _deviceName;

  PFN_vkGetInstanceProcAddr _getInstanceProcAddr = nullptr;
  PFN_vkDestroyInstance _destroyInstance = nullptr;
  PFN_vkDestroyDevice _destroyDevice = nullptr;
  PFN_vkDeviceWaitIdle _deviceWaitIdle = nullptr;
  PFN_vkCreateImage _createImage = nullptr;
  PFN_vkDestroyImage _destroyImage = nullptr;
  PFN_vkGetImageMemoryRequirements _getImageMemoryRequirements = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties _getMemoryProperties = nullptr;
  PFN_vkAllocateMemory _allocateMemory = nullptr;
  PFN_vkFreeMemory _freeMemory = nullptr;
  PFN_vkBindImageMemory _bindImageMemory = nullptr;
  PFN_vkDestroyCommandPool _destroyCommandPool = nullptr;
  PFN_vkDestroyFence _destroyFence = nullptr;
  PFN_vkBeginCommandBuffer _beginCommandBuffer = nullptr;
  PFN_vkEndCommandBuffer _endCommandBuffer = nullptr;
  PFN_vkResetCommandBuffer _resetCommandBuffer = nullptr;
  PFN_vkCmdPipelineBarrier _cmdPipelineBarrier = nullptr;
  PFN_vkCmdCopyImage _cmdCopyImage = nullptr;
  PFN_vkQueueSubmit _queueSubmit = nullptr;
  PFN_vkWaitForFences _waitForFences = nullptr;
  PFN_vkResetFences _resetFences = nullptr;
#ifdef _WIN32
  PFN_vkGetMemoryWin32HandleKHR _getMemoryHandle = nullptr;
#else
  PFN_vkGetMemoryFdKHR _getMemoryHandle = nullptr;
#endif
};

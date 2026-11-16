#include "PhXrVulkan.hpp"

#include <gpu/PhGpuDevice.hpp>

#include <algorithm>
#include <cstring>
#include <format>
#ifndef _WIN32
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace {

// How SDL makes the image of a texture that is sampled and drawn into: the
// engine opens the memory with an image of its own, and the two have to be one
// image. Nothing in a handle of Vulkan memory would tell them apart.
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageUsageFlags kUsage =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
#ifdef _WIN32
constexpr VkExternalMemoryHandleTypeFlagBits kHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr const char *kMemoryExtension =
    VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
constexpr const char *kMemoryFunction = "vkGetMemoryWin32HandleKHR";
#else
constexpr VkExternalMemoryHandleTypeFlagBits kHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr const char *kMemoryExtension =
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
constexpr const char *kMemoryFunction = "vkGetMemoryFdKHR";
#endif

void *openLibrary() {
#ifdef _WIN32
  return LoadLibraryA("vulkan-1.dll");
#else
  void *library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  return library ? library : dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#endif
}

void *symbolOf(void *library, const char *name) {
#ifdef _WIN32
  return reinterpret_cast<void *>(
      GetProcAddress(static_cast<HMODULE>(library), name));
#else
  return dlsym(library, name);
#endif
}

void closeLibrary(void *library) {
#ifdef _WIN32
  FreeLibrary(static_cast<HMODULE>(library));
#else
  dlclose(library);
#endif
}

template <typename Function>
bool xrFunction(XrInstance instance, const char *name, Function &function) {
  PFN_xrVoidFunction found = nullptr;
  if (xrGetInstanceProcAddr(instance, name, &found) != XR_SUCCESS || !found)
    return false;
  function = reinterpret_cast<Function>(found);
  return true;
}

} // namespace

std::shared_ptr<PhXrGraphics> phXrOpenVulkan(XrInstance instance,
                                             XrSystemId system,
                                             PhGpuDevice &engine,
                                             std::string &why) {
  auto vulkan = PhXrVulkan::open(instance, system, why);
  if (!vulkan)
    return nullptr;
  // ⚠️ Vulkan does not refuse the memory of another GPU: opening it is
  // undefined. On a machine with two, the runtime picks the one its headset is
  // on and SDL the fastest, and they need not agree.
  if (engine.adapterId() != vulkan->adapter()) {
    why = std::format("The headset is on another GPU ({}) than the engine: run "
                      "the engine on that one.",
                      vulkan->deviceName());
    return nullptr;
  }
  return vulkan;
}

PhXrVulkan::PhXrVulkan() = default;

PhXrVulkan::~PhXrVulkan() {
  if (_device) {
    _deviceWaitIdle(_device);
    if (_fence)
      _destroyFence(_device, _fence, nullptr);
    if (_pool)
      _destroyCommandPool(_device, _pool, nullptr);
    _destroyDevice(_device, nullptr);
  }
  if (_instance)
    _destroyInstance(_instance, nullptr);
  if (_library)
    closeLibrary(_library);
}

std::shared_ptr<PhXrVulkan> PhXrVulkan::open(XrInstance xr, XrSystemId system,
                                             std::string &why) {
  PFN_xrGetVulkanGraphicsRequirements2KHR getRequirements = nullptr;
  PFN_xrCreateVulkanInstanceKHR createInstance = nullptr;
  PFN_xrGetVulkanGraphicsDevice2KHR getDevice = nullptr;
  PFN_xrCreateVulkanDeviceKHR createDevice = nullptr;
  if (!xrFunction(xr, "xrGetVulkanGraphicsRequirements2KHR", getRequirements) ||
      !xrFunction(xr, "xrCreateVulkanInstanceKHR", createInstance) ||
      !xrFunction(xr, "xrGetVulkanGraphicsDevice2KHR", getDevice) ||
      !xrFunction(xr, "xrCreateVulkanDeviceKHR", createDevice)) {
    why = "The OpenXR runtime has no Vulkan support.";
    return nullptr;
  }

  std::shared_ptr<PhXrVulkan> vulkan(new PhXrVulkan());
  vulkan->_library = openLibrary();
  if (!vulkan->_library) {
    why = "No Vulkan library on this machine.";
    return nullptr;
  }
  vulkan->_getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      symbolOf(vulkan->_library, "vkGetInstanceProcAddr"));
  if (!vulkan->_getInstanceProcAddr) {
    why = "The Vulkan library has no way in.";
    return nullptr;
  }

  // Required before anything else, whatever the answer is.
  XrGraphicsRequirementsVulkan2KHR requirements{
      XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
  if (XR_FAILED(getRequirements(xr, system, &requirements))) {
    why = "The OpenXR runtime does not say what it needs of Vulkan.";
    return nullptr;
  }
  const uint32_t apiVersion =
      XR_VERSION_MINOR(requirements.minApiVersionSupported) > 1 ||
              XR_VERSION_MAJOR(requirements.minApiVersionSupported) > 1
          ? VK_MAKE_API_VERSION(
                0, XR_VERSION_MAJOR(requirements.minApiVersionSupported),
                XR_VERSION_MINOR(requirements.minApiVersionSupported), 0)
          : VK_API_VERSION_1_1;

  VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  application.pApplicationName = "Phantom Studio";
  application.apiVersion = apiVersion;
  VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  instanceInfo.pApplicationInfo = &application;
  XrVulkanInstanceCreateInfoKHR xrInstanceInfo{
      XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
  xrInstanceInfo.systemId = system;
  xrInstanceInfo.pfnGetInstanceProcAddr = vulkan->_getInstanceProcAddr;
  xrInstanceInfo.vulkanCreateInfo = &instanceInfo;
  VkResult result = VK_SUCCESS;
  if (XR_FAILED(
          createInstance(xr, &xrInstanceInfo, &vulkan->_instance, &result)) ||
      result != VK_SUCCESS) {
    why = std::format("The OpenXR runtime could not make a Vulkan instance "
                      "(VkResult {}).",
                      static_cast<int>(result));
    return nullptr;
  }
  if (!vulkan->load(why))
    return nullptr;

  XrVulkanGraphicsDeviceGetInfoKHR deviceGet{
      XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
  deviceGet.systemId = system;
  deviceGet.vulkanInstance = vulkan->_instance;
  if (XR_FAILED(getDevice(xr, &deviceGet, &vulkan->_physical))) {
    why = "The OpenXR runtime does not say which GPU its headset is on.";
    return nullptr;
  }

  const auto instanceFunction = [&](const char *name) {
    return vulkan->_getInstanceProcAddr(vulkan->_instance, name);
  };
  auto getProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      instanceFunction("vkGetPhysicalDeviceProperties2"));
  auto getQueueFamilies =
      reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
          instanceFunction("vkGetPhysicalDeviceQueueFamilyProperties"));
  if (!getProperties2 || !getQueueFamilies) {
    why = "The Vulkan instance is too old to share pictures (needs 1.1).";
    return nullptr;
  }
  VkPhysicalDeviceIDProperties idProperties{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 properties{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &idProperties};
  getProperties2(vulkan->_physical, &properties);
  std::memcpy(vulkan->_adapter.device.data(), idProperties.deviceUUID,
              vulkan->_adapter.device.size());
  std::memcpy(vulkan->_adapter.driver.data(), idProperties.driverUUID,
              vulkan->_adapter.driver.size());
  vulkan->_deviceName = properties.properties.deviceName;

  uint32_t familyCount = 0;
  getQueueFamilies(vulkan->_physical, &familyCount, nullptr);
  std::vector<VkQueueFamilyProperties> families(familyCount);
  getQueueFamilies(vulkan->_physical, &familyCount, families.data());
  const auto family =
      std::find_if(families.begin(), families.end(), [](const auto &entry) {
        return entry.queueFlags & VK_QUEUE_GRAPHICS_BIT;
      });
  if (family == families.end()) {
    why = "The headset's GPU has no graphics queue.";
    return nullptr;
  }
  vulkan->_queueFamily = static_cast<uint32_t>(family - families.begin());

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queueInfo.queueFamilyIndex = vulkan->_queueFamily;
  queueInfo.queueCount = 1;
  queueInfo.pQueuePriorities = &priority;
  VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  deviceInfo.queueCreateInfoCount = 1;
  deviceInfo.pQueueCreateInfos = &queueInfo;
  deviceInfo.enabledExtensionCount = 1;
  deviceInfo.ppEnabledExtensionNames = &kMemoryExtension;
  XrVulkanDeviceCreateInfoKHR xrDeviceInfo{
      XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
  xrDeviceInfo.systemId = system;
  xrDeviceInfo.pfnGetInstanceProcAddr = vulkan->_getInstanceProcAddr;
  xrDeviceInfo.vulkanPhysicalDevice = vulkan->_physical;
  xrDeviceInfo.vulkanCreateInfo = &deviceInfo;
  if (XR_FAILED(createDevice(xr, &xrDeviceInfo, &vulkan->_device, &result)) ||
      result != VK_SUCCESS) {
    why = std::format("The OpenXR runtime could not make a Vulkan device "
                      "(VkResult {}).",
                      static_cast<int>(result));
    return nullptr;
  }

  auto getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      instanceFunction("vkGetDeviceProcAddr"));
  const auto deviceFunction = [&](const char *name) {
    return getDeviceProcAddr(vulkan->_device, name);
  };
#define PH_XR_DEVICE(member, name)                                             \
  vulkan->member = reinterpret_cast<PFN_##name>(deviceFunction(#name));
  PH_XR_DEVICE(_destroyDevice, vkDestroyDevice)
  PH_XR_DEVICE(_deviceWaitIdle, vkDeviceWaitIdle)
  PH_XR_DEVICE(_createImage, vkCreateImage)
  PH_XR_DEVICE(_destroyImage, vkDestroyImage)
  PH_XR_DEVICE(_getImageMemoryRequirements, vkGetImageMemoryRequirements)
  PH_XR_DEVICE(_allocateMemory, vkAllocateMemory)
  PH_XR_DEVICE(_freeMemory, vkFreeMemory)
  PH_XR_DEVICE(_bindImageMemory, vkBindImageMemory)
  PH_XR_DEVICE(_destroyCommandPool, vkDestroyCommandPool)
  PH_XR_DEVICE(_destroyFence, vkDestroyFence)
  PH_XR_DEVICE(_beginCommandBuffer, vkBeginCommandBuffer)
  PH_XR_DEVICE(_endCommandBuffer, vkEndCommandBuffer)
  PH_XR_DEVICE(_resetCommandBuffer, vkResetCommandBuffer)
  PH_XR_DEVICE(_cmdPipelineBarrier, vkCmdPipelineBarrier)
  PH_XR_DEVICE(_cmdCopyImage, vkCmdCopyImage)
  PH_XR_DEVICE(_queueSubmit, vkQueueSubmit)
  PH_XR_DEVICE(_waitForFences, vkWaitForFences)
  PH_XR_DEVICE(_resetFences, vkResetFences)
#undef PH_XR_DEVICE
#ifdef _WIN32
  vulkan->_getMemoryHandle = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
      deviceFunction(kMemoryFunction));
#else
  vulkan->_getMemoryHandle =
      reinterpret_cast<PFN_vkGetMemoryFdKHR>(deviceFunction(kMemoryFunction));
#endif
  if (!vulkan->_getMemoryHandle) {
    why = "The headset's Vulkan device cannot share pictures.";
    return nullptr;
  }

  auto getQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(
      deviceFunction("vkGetDeviceQueue"));
  getQueue(vulkan->_device, vulkan->_queueFamily, 0, &vulkan->_queue);
  auto createPool = reinterpret_cast<PFN_vkCreateCommandPool>(
      deviceFunction("vkCreateCommandPool"));
  auto allocateCommands = reinterpret_cast<PFN_vkAllocateCommandBuffers>(
      deviceFunction("vkAllocateCommandBuffers"));
  auto createFence =
      reinterpret_cast<PFN_vkCreateFence>(deviceFunction("vkCreateFence"));
  VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  poolInfo.queueFamilyIndex = vulkan->_queueFamily;
  VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkCommandBufferAllocateInfo commandsInfo{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  if (createPool(vulkan->_device, &poolInfo, nullptr, &vulkan->_pool) !=
          VK_SUCCESS ||
      createFence(vulkan->_device, &fenceInfo, nullptr, &vulkan->_fence) !=
          VK_SUCCESS) {
    why = "The headset's Vulkan device is out of resources.";
    return nullptr;
  }
  commandsInfo.commandPool = vulkan->_pool;
  commandsInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  commandsInfo.commandBufferCount = 1;
  if (allocateCommands(vulkan->_device, &commandsInfo, &vulkan->_commands) !=
      VK_SUCCESS) {
    why = "The headset's Vulkan device is out of resources.";
    return nullptr;
  }
  vulkan->_binding.instance = vulkan->_instance;
  vulkan->_binding.physicalDevice = vulkan->_physical;
  vulkan->_binding.device = vulkan->_device;
  vulkan->_binding.queueFamilyIndex = vulkan->_queueFamily;
  vulkan->_binding.queueIndex = 0;
  return vulkan;
}

bool PhXrVulkan::load(std::string &why) {
  _destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(
      _getInstanceProcAddr(_instance, "vkDestroyInstance"));
  _getMemoryProperties =
      reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
          _getInstanceProcAddr(_instance,
                               "vkGetPhysicalDeviceMemoryProperties"));
  if (!_destroyInstance || !_getMemoryProperties) {
    why = "The Vulkan instance is missing what it should have.";
    return false;
  }
  return true;
}

int64_t PhXrVulkan::swapchainFormat() const { return VK_FORMAT_R8G8B8A8_SRGB; }

std::vector<uint64_t> PhXrVulkan::swapchainImages(XrSwapchain swapchain) {
  uint32_t count = 0;
  xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr);
  std::vector<XrSwapchainImageVulkan2KHR> images(
      count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
  xrEnumerateSwapchainImages(
      swapchain, count, &count,
      reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data()));
  std::vector<uint64_t> result;
  for (const auto &image : images)
    result.push_back(reinterpret_cast<uint64_t>(image.image));
  return result;
}

bool PhXrVulkan::makeImage(uint32_t width, uint32_t height, VkImage &image,
                           VkDeviceMemory &memory,
                           PhGpuExternalTexture &external) {
  VkExternalMemoryImageCreateInfo externalInfo{
      VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
  externalInfo.handleTypes = kHandleType;
  VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                              &externalInfo};
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = kFormat;
  imageInfo.extent = {width, height, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = kUsage;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (_createImage(_device, &imageInfo, nullptr, &image) != VK_SUCCESS)
    return false;

  VkMemoryRequirements requirements{};
  _getImageMemoryRequirements(_device, image, &requirements);
  VkPhysicalDeviceMemoryProperties properties{};
  _getMemoryProperties(_physical, &properties);
  uint32_t memoryType = VK_MAX_MEMORY_TYPES;
  for (uint32_t i = 0;
       i < properties.memoryTypeCount && memoryType == VK_MAX_MEMORY_TYPES; ++i)
    if ((requirements.memoryTypeBits & (1u << i)) &&
        (properties.memoryTypes[i].propertyFlags &
         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
      memoryType = i;

  VkMemoryDedicatedAllocateInfo dedicatedInfo{
      VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicatedInfo.image = image;
  VkExportMemoryAllocateInfo exportInfo{
      VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicatedInfo};
  exportInfo.handleTypes = kHandleType;
  VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                    &exportInfo};
  allocateInfo.allocationSize = requirements.size;
  allocateInfo.memoryTypeIndex = memoryType;
  if (memoryType == VK_MAX_MEMORY_TYPES ||
      _allocateMemory(_device, &allocateInfo, nullptr, &memory) != VK_SUCCESS ||
      _bindImageMemory(_device, image, memory, 0) != VK_SUCCESS)
    return false;

  external.adapter = _adapter;
  external.memorySize = requirements.size;
  external.memoryType = memoryType;
#ifdef _WIN32
  VkMemoryGetWin32HandleInfoKHR handleInfo{
      VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
  handleInfo.memory = memory;
  handleInfo.handleType = kHandleType;
  HANDLE handle = nullptr;
  if (_getMemoryHandle(_device, &handleInfo, &handle) != VK_SUCCESS)
    return false;
  external.kind = PhGpuExternalTexture::Kind::VulkanWin32Handle;
  external.handle = reinterpret_cast<uintptr_t>(handle);
#else
  VkMemoryGetFdInfoKHR handleInfo{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
  handleInfo.memory = memory;
  handleInfo.handleType = kHandleType;
  int fd = -1;
  if (_getMemoryHandle(_device, &handleInfo, &fd) != VK_SUCCESS)
    return false;
  external.kind = PhGpuExternalTexture::Kind::VulkanFd;
  external.handle = static_cast<uintptr_t>(fd);
#endif
  return true;
}

PhXrGraphics::Shared PhXrVulkan::makeShared(uint32_t width, uint32_t height) {
  struct Allocation {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
  };
  PhGpuSharedSwapchain::Desc desc;
  desc.width = width;
  desc.height = height;
  desc.format = PhGpuTextureFormat::RGBA8;
  std::vector<Allocation> allocations;
  Shared shared;
  const auto releaseAll = [](std::shared_ptr<PhXrVulkan> self,
                             std::vector<Allocation> images,
                             std::vector<PhGpuExternalTexture> handles) {
    for (const PhGpuExternalTexture &handle : handles) {
#ifdef _WIN32
      CloseHandle(reinterpret_cast<HANDLE>(handle.handle));
#else
      close(static_cast<int>(handle.handle));
#endif
    }
    if (!self)
      return;
    self->_deviceWaitIdle(self->_device);
    for (const Allocation &allocation : images) {
      if (allocation.image)
        self->_destroyImage(self->_device, allocation.image, nullptr);
      if (allocation.memory)
        self->_freeMemory(self->_device, allocation.memory, nullptr);
    }
  };
  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
    Allocation allocation;
    PhGpuExternalTexture external;
    if (!makeImage(width, height, allocation.image, allocation.memory,
                   external)) {
      allocations.push_back(allocation);
      releaseAll(nullptr, {}, desc.textures);
      for (const Allocation &made : allocations) {
        if (made.image)
          _destroyImage(_device, made.image, nullptr);
        if (made.memory)
          _freeMemory(_device, made.memory, nullptr);
      }
      return {};
    }
    allocations.push_back(allocation);
    shared.images.push_back(reinterpret_cast<uint64_t>(allocation.image));
    desc.textures.push_back(external);
  }
  std::vector<PhGpuExternalTexture> handles = desc.textures;
  // This device stays for as long as anyone has the textures open: the engine
  // lets go of them on a later step of its own, and the session may be long
  // gone.
  shared.swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc),
      [self = shared_from_this(), allocations, handles, releaseAll] {
        releaseAll(self, allocations, handles);
      });
  return shared;
}

bool PhXrVulkan::copy(uint64_t fromImage, uint64_t toImage, uint32_t width,
                      uint32_t height) {
  const auto from = reinterpret_cast<VkImage>(fromImage);
  const auto to = reinterpret_cast<VkImage>(toImage);
  _resetCommandBuffer(_commands, 0);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (_beginCommandBuffer(_commands, &begin) != VK_SUCCESS)
    return false;

  const auto barrier = [](VkImage image, VkImageLayout fromLayout,
                          VkImageLayout toLayout, VkAccessFlags fromAccess,
                          VkAccessFlags toAccess) {
    VkImageMemoryBarrier memory{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    memory.srcAccessMask = fromAccess;
    memory.dstAccessMask = toAccess;
    memory.oldLayout = fromLayout;
    memory.newLayout = toLayout;
    memory.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    memory.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    memory.image = image;
    memory.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return memory;
  };
  // ⚠️ The engine's picture rests where SDL leaves a sampled texture, and has to
  // be back there before SDL next draws into it: SDL does not know this copy
  // happened. The runtime's image comes in as a colour target, by the OpenXR
  // Vulkan binding's rule, and goes back as one.
  const VkImageMemoryBarrier before[] = {
      barrier(from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT,
              VK_ACCESS_TRANSFER_READ_BIT),
      barrier(to, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
              VK_ACCESS_TRANSFER_WRITE_BIT)};
  _cmdPipelineBarrier(_commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                      2, before);
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {width, height, 1};
  // Bytes as they are. The picture is already display-encoded, and the
  // runtime's image says sRGB: its compositor takes them out of that again.
  _cmdCopyImage(_commands, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  const VkImageMemoryBarrier after[] = {
      barrier(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT),
      barrier(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT)};
  _cmdPipelineBarrier(_commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                      nullptr, 2, after);
  if (_endCommandBuffer(_commands) != VK_SUCCESS)
    return false;

  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &_commands;
  if (_queueSubmit(_queue, 1, &submit, _fence) != VK_SUCCESS)
    return false;
  // Over before the picture is given back for the engine to draw into again.
  _waitForFences(_device, 1, &_fence, VK_TRUE, 1'000'000'000);
  _resetFences(_device, 1, &_fence);
  return true;
}

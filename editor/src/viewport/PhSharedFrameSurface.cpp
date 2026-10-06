#include "PhSharedFrameSurface.hpp"
#include <PhEngine.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLog.hpp>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <atomic>
#include <vector>

// Vulkan shares memory by file descriptor here; on Windows Qt Quick draws
// with Direct3D 12 and never gets this far.
#if QT_CONFIG(vulkan) && defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN) &&        \
    __has_include(<vulkan/vulkan.h>)
#define PH_SHARED_SURFACE_VULKAN 1
#endif

namespace {
std::atomic<bool> engineRefused{false};
}

void PhSharedFrameSurface::noteEngineRefused() { engineRefused = true; }

bool PhSharedFrameSurface::engineRefuses() { return engineRefused; }

#if defined(Q_OS_WIN)
#include <QtQuick/qsgtexture_platform.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

class PhSharedFrameSurface::Device {
public:
  ComPtr<ID3D12Device> d3d12;
};

struct PhSharedFrameSurface::Impl {
  QSize size;
  // Ours as Qt's device sees them. The engine opens the same memory by the
  // handles the swapchain carries.
  std::vector<ComPtr<ID3D12Resource>> textures;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *window) {
  if (!window || !PhGpuTexture::supportsExternal())
    return nullptr;
  // The way back to pixels, for telling a fault in the sharing from one in
  // what is drawn.
  if (qEnvironmentVariable("PH_SHARED_VIEW_TEXTURES") == QLatin1String("0"))
    return nullptr;
  QSGRendererInterface *renderer = window->rendererInterface();
  if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Direct3D12)
    return nullptr;
  auto *d3d12 = static_cast<ID3D12Device *>(
      renderer->getResource(window, QSGRendererInterface::DeviceResource));
  if (!d3d12)
    return nullptr;
  auto device = std::make_shared<Device>();
  device->d3d12 = d3d12;
  return device;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &device,
                             const QSize &pixelSize) {
  if (!device || !device->d3d12 || pixelSize.isEmpty() || engineRefused)
    return nullptr;

  PhGpuSharedSwapchain::Desc desc;
  desc.width = static_cast<uint32_t>(pixelSize.width());
  desc.height = static_cast<uint32_t>(pixelSize.height());
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget;

  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC textureDesc{};
  textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  textureDesc.Width = desc.width;
  textureDesc.Height = desc.height;
  textureDesc.DepthOrArraySize = 1;
  textureDesc.MipLevels = 1;
  textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  textureDesc.SampleDesc.Count = 1;
  // What the swapchain's usage says the engine may do with them.
  textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

  std::vector<ComPtr<ID3D12Resource>> textures;
  std::vector<HANDLE> handles;
  const auto closeHandles = [](const std::vector<HANDLE> &opened) {
    for (HANDLE handle : opened)
      CloseHandle(handle);
  };

  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
    // COMMON, and left there: it is the state a shared texture rests in, the
    // one each side can read it from without knowing what the other did.
    ComPtr<ID3D12Resource> texture;
    HANDLE handle = nullptr;
    if (FAILED(device->d3d12->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_SHARED, &textureDesc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))) ||
        FAILED(device->d3d12->CreateSharedHandle(
            texture.Get(), nullptr, GENERIC_ALL, nullptr, &handle))) {
      closeHandles(handles);
      return nullptr;
    }
    textures.push_back(std::move(texture));
    handles.push_back(handle);
    desc.textures.push_back({PhGpuExternalTexture::Kind::D3D12Handle,
                             reinterpret_cast<uintptr_t>(handle)});
  }

  std::shared_ptr<PhSharedFrameSurface> surface(new PhSharedFrameSurface);
  surface->_impl->size = pixelSize;
  surface->_impl->textures = std::move(textures);
  // The handles stay open as long as anyone holds the swapchain: the runtime
  // opens them when it gets to the request, which may be after this surface
  // has been replaced by one of another size.
  surface->_impl->swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc),
      [handles = std::move(handles), closeHandles] { closeHandles(handles); });
  return surface;
}

QSGTexture *PhSharedFrameSurface::createTexture(int index, QQuickWindow *window,
                                                bool hasAlpha) const {
  if (!window || index < 0 ||
      static_cast<size_t>(index) >= _impl->textures.size())
    return nullptr;
  // Qt is told the texture is already where a pixel shader reads it, so it
  // issues no transition of its own: a texture in COMMON is promoted to that
  // state by being read, and decays back when the frame has run.
  return QNativeInterface::QSGD3D12Texture::fromNative(
      _impl->textures[index].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
      window, _impl->size,
      hasAlpha ? QQuickWindow::TextureHasAlphaChannel
               : QQuickWindow::CreateTextureOptions{});
}

void PhSharedFrameSurface::useEngineAdapter() {
  if (qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX"))
    return;

  ComPtr<IDXGIFactory6> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return;
  // How the engine's device picks its adapter (SDL's Direct3D 12 driver).
  ComPtr<IDXGIAdapter1> engineAdapter;
  DXGI_ADAPTER_DESC1 engineDesc{};
  if (FAILED(factory->EnumAdapterByGpuPreference(
          0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
          IID_PPV_ARGS(&engineAdapter))) ||
      FAILED(engineAdapter->GetDesc1(&engineDesc)))
    return;

  // Qt takes the first adapter unless told which.
  ComPtr<IDXGIAdapter1> adapter;
  for (UINT index = 0;
       factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND;
       ++index) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc)) &&
        desc.AdapterLuid.LowPart == engineDesc.AdapterLuid.LowPart &&
        desc.AdapterLuid.HighPart == engineDesc.AdapterLuid.HighPart) {
      if (index != 0) {
        qputenv("QT_D3D_ADAPTER_INDEX", QByteArray::number(index));
        PH_LOG_INFO("Editor draws on adapter {} ({}), the one the engine is on",
                    index,
                    QString::fromWCharArray(desc.Description).toStdString());
      }
      return;
    }
    adapter.Reset();
  }
}

#elif defined(PH_SHARED_SURFACE_VULKAN)
#include <QQuickRenderControl>
#include <QVulkanDeviceFunctions>
#include <QVulkanFunctions>
#include <QVulkanInstance>
#include <QtQuick/qsgtexture_platform.h>
#include <cstring>
#include <mutex>
#include <span>
#include <unistd.h>

namespace {

// How SDL makes the image of a texture with the usage the swapchain says
// (sampled, and a colour target). The engine opens the memory with an image
// of its own, and the two have to be the same image: a descriptor of Vulkan
// memory carries nothing that would tell them apart.
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageUsageFlags kUsage =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr VkExternalMemoryHandleTypeFlagBits kHandleType =
    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

// The extensions the textures take. All but the last are core from Vulkan
// 1.1 on, and named all the same: the instance Qt makes may be a 1.0 one,
// where they are what the last depends on.
constexpr const char *kInstanceExtensions[] = {
    VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME};
constexpr const char *kDeviceExtensions[] = {
    VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
    VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME};

// Names `extensions` in the variable Qt reads the ones to enable from, next
// to whatever is named there already. Qt leaves out those the driver lacks.
void requestExtensions(const char *variable,
                       std::span<const char *const> extensions) {
  QByteArrayList requested = qgetenv(variable).split(';');
  requested.removeAll(QByteArray());
  for (const char *extension : extensions)
    if (!requested.contains(extension))
      requested.append(extension);
  qputenv(variable, requested.join(';'));
}

// A command that is core from Vulkan 1.1 on and an extension's before, under
// whichever name the instance answers to.
template <typename Function>
Function instanceCommand(QVulkanInstance *instance, const char *core,
                         const char *extension) {
  if (auto function = instance->getInstanceProcAddr(core))
    return reinterpret_cast<Function>(function);
  return reinterpret_cast<Function>(instance->getInstanceProcAddr(extension));
}

// Why a window's views are sent pixels. Said once: every view would say the
// same, and nothing else tells a reader of the log which way they arrive.
std::nullptr_t noSharing(const char *why) {
  static std::atomic<bool> said{false};
  if (!said.exchange(true))
    PH_LOG_INFO("Views are sent pixels rather than GPU textures: {}", why);
  return nullptr;
}

struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
};

// The instance a window's scene graph draws through. A QQuickWidget's own
// window is never shown and may not have been given one: then it is that of
// the window it is drawn into.
QVulkanInstance *instanceOf(QQuickWindow *window) {
  QSGRendererInterface *renderer = window->rendererInterface();
  if (auto *instance = static_cast<QVulkanInstance *>(renderer->getResource(
          window, QSGRendererInterface::VulkanInstanceResource)))
    return instance;
  if (QVulkanInstance *instance = window->vulkanInstance())
    return instance;
  QWindow *shown = QQuickRenderControl::renderWindowFor(window);
  return shown ? shown->vulkanInstance() : nullptr;
}

VkDevice vulkanDeviceOf(QQuickWindow *window) {
  QSGRendererInterface *renderer =
      window ? window->rendererInterface() : nullptr;
  if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Vulkan)
    return VK_NULL_HANDLE;
  auto *device = static_cast<VkDevice *>(
      renderer->getResource(window, QSGRendererInterface::DeviceResource));
  return device ? *device : VK_NULL_HANDLE;
}

// Which GPU a physical device is, as the engine says which one it is on.
// Invalid on a device older than Vulkan 1.1, which could not share anyway.
PhGpuAdapterId adapterIdOf(QVulkanInstance *instance,
                           VkPhysicalDevice physicalDevice) {
  PhGpuAdapterId id;
  VkPhysicalDeviceProperties properties{};
  instance->functions()->vkGetPhysicalDeviceProperties(physicalDevice,
                                                       &properties);
  auto getProperties2 = instanceCommand<PFN_vkGetPhysicalDeviceProperties2>(
      instance, "vkGetPhysicalDeviceProperties2",
      "vkGetPhysicalDeviceProperties2KHR");
  if (!getProperties2 || properties.apiVersion < VK_API_VERSION_1_1)
    return id;
  VkPhysicalDeviceIDProperties idProperties{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 properties2{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &idProperties};
  getProperties2(physicalDevice, &properties2);
  std::memcpy(id.device.data(), idProperties.deviceUUID, id.device.size());
  std::memcpy(id.driver.data(), idProperties.driverUUID, id.driver.size());
  return id;
}

} // namespace

// ⚠️ Unlike a Direct3D device, a VkDevice is not kept alive by being held: it
// goes when Qt lets go of it, whoever else still has images on it. So the
// images are kept here, where the end of the scene graph can reach them
// (invalidate) -- a surface may well outlive it, held by a feed or a view
// that has not been drawn since.
class PhSharedFrameSurface::Device {
public:
  QVulkanFunctions *instanceFunctions = nullptr;
  QVulkanDeviceFunctions *functions = nullptr;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkGetMemoryFdKHR getMemoryFd = nullptr;
  PhGpuAdapterId adapter;

  // An image SDL can open the memory of, and how to: false once the scene
  // graph is gone, and when the device will not make one.
  bool makeImage(uint32_t width, uint32_t height, Image &image,
                 PhGpuExternalTexture &external) {
    std::lock_guard lock(_mutex);
    if (_lost)
      return false;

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
    if (functions->vkCreateImage(device, &imageInfo, nullptr, &image.image) !=
        VK_SUCCESS)
      return false;

    VkMemoryRequirements requirements{};
    functions->vkGetImageMemoryRequirements(device, image.image, &requirements);
    VkPhysicalDeviceMemoryProperties memory{};
    instanceFunctions->vkGetPhysicalDeviceMemoryProperties(physicalDevice,
                                                           &memory);
    uint32_t memoryType = VK_MAX_MEMORY_TYPES;
    for (uint32_t i = 0;
         i < memory.memoryTypeCount && memoryType == VK_MAX_MEMORY_TYPES; ++i)
      if ((requirements.memoryTypeBits & (1u << i)) &&
          (memory.memoryTypes[i].propertyFlags &
           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        memoryType = i;

    // An allocation of its own: it is what a shared image is bound to, and
    // what the engine binds its image to in turn.
    VkMemoryDedicatedAllocateInfo dedicatedInfo{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicatedInfo.image = image.image;
    VkExportMemoryAllocateInfo exportInfo{
        VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicatedInfo};
    exportInfo.handleTypes = kHandleType;
    VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                      &exportInfo};
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (memoryType == VK_MAX_MEMORY_TYPES ||
        functions->vkAllocateMemory(device, &allocateInfo, nullptr,
                                    &image.memory) != VK_SUCCESS ||
        functions->vkBindImageMemory(device, image.image, image.memory, 0) !=
            VK_SUCCESS) {
      destroy(image);
      return false;
    }
    int fd = -1;
    VkMemoryGetFdInfoKHR fdInfo{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    fdInfo.memory = image.memory;
    fdInfo.handleType = kHandleType;
    if (getMemoryFd(device, &fdInfo, &fd) != VK_SUCCESS) {
      destroy(image);
      return false;
    }
    _images.push_back(image);

    external.kind = PhGpuExternalTexture::Kind::VulkanFd;
    external.handle = static_cast<uintptr_t>(fd);
    external.adapter = adapter;
    external.memorySize = requirements.size;
    external.memoryType = memoryType;
    return true;
  }

  // Does nothing once the scene graph is gone: they went with it.
  void releaseImages(const std::vector<Image> &images) {
    std::lock_guard lock(_mutex);
    if (_lost)
      return;
    for (const Image &image : images) {
      std::erase_if(_images, [&](const Image &kept) {
        return kept.image == image.image;
      });
      destroy(image);
    }
  }

  // The scene graph is going, and the VkDevice may be next: every image still
  // on it goes now, while there is a device to destroy it on. Nothing shows
  // them any more -- the nodes went first.
  void invalidate() {
    std::lock_guard lock(_mutex);
    for (const Image &image : _images)
      destroy(image);
    _images.clear();
    _lost = true;
  }

  bool lost() const {
    std::lock_guard lock(_mutex);
    return _lost;
  }

private:
  void destroy(const Image &image) {
    if (image.image)
      functions->vkDestroyImage(device, image.image, nullptr);
    if (image.memory)
      functions->vkFreeMemory(device, image.memory, nullptr);
  }

  mutable std::mutex _mutex;
  std::vector<Image> _images;
  bool _lost = false;
};

struct PhSharedFrameSurface::Impl {
  QSize size;
  std::shared_ptr<Device> device;
  // Ours as Qt's device sees them. The engine opens the same memory by the
  // descriptors the swapchain carries.
  std::vector<Image> images;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;

  ~Impl() {
    if (device)
      device->releaseImages(images);
  }
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *window) {
  if (!window || !PhGpuTexture::supportsExternal())
    return nullptr;
  // The way back to pixels, for telling a fault in the sharing from one in
  // what is drawn.
  if (qEnvironmentVariable("PH_SHARED_VIEW_TEXTURES") == QLatin1String("0"))
    return nullptr;
  QSGRendererInterface *renderer = window->rendererInterface();
  if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Vulkan)
    return noSharing("Qt Quick does not draw with Vulkan");
  const VkDevice vulkanDevice = vulkanDeviceOf(window);
  if (!vulkanDevice)
    return noSharing("Qt Quick has no Vulkan device yet");
  auto *physicalDevice = static_cast<VkPhysicalDevice *>(renderer->getResource(
      window, QSGRendererInterface::PhysicalDeviceResource));
  QVulkanInstance *instance = instanceOf(window);
  if (!physicalDevice || !*physicalDevice || !instance)
    return noSharing("Qt Quick does not say which Vulkan device it draws on");

  auto device = std::make_shared<Device>();
  device->instanceFunctions = instance->functions();
  device->functions = instance->deviceFunctions(vulkanDevice);
  device->physicalDevice = *physicalDevice;
  device->device = vulkanDevice;
  device->adapter = adapterIdOf(instance, *physicalDevice);
  if (!device->adapter.isValid())
    return noSharing("Qt Quick's Vulkan device does not say which GPU it is");
  // Null unless the device was created with VK_KHR_external_memory_fd, which
  // Qt does when asked to before its first window (useEngineAdapter).
  device->getMemoryFd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
      device->instanceFunctions->vkGetDeviceProcAddr(vulkanDevice,
                                                     "vkGetMemoryFdKHR"));
  if (!device->getMemoryFd)
    return noSharing("Qt Quick's Vulkan device was made without "
                     "VK_KHR_external_memory_fd");

  // Whether memory of such an image can be handed over at all is the
  // driver's to say.
  auto getFormatProperties =
      instanceCommand<PFN_vkGetPhysicalDeviceImageFormatProperties2>(
          instance, "vkGetPhysicalDeviceImageFormatProperties2",
          "vkGetPhysicalDeviceImageFormatProperties2KHR");
  VkPhysicalDeviceExternalImageFormatInfo externalInfo{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
  externalInfo.handleType = kHandleType;
  VkPhysicalDeviceImageFormatInfo2 formatInfo{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &externalInfo};
  formatInfo.format = kFormat;
  formatInfo.type = VK_IMAGE_TYPE_2D;
  formatInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  formatInfo.usage = kUsage;
  VkExternalImageFormatProperties externalProperties{
      VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
  VkImageFormatProperties2 formatProperties{
      VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &externalProperties};
  constexpr VkExternalMemoryFeatureFlags shareable =
      VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT |
      VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
  if (!getFormatProperties ||
      getFormatProperties(*physicalDevice, &formatInfo, &formatProperties) !=
          VK_SUCCESS ||
      (externalProperties.externalMemoryProperties.externalMemoryFeatures &
       shareable) != shareable)
    return noSharing("the Vulkan driver does not share the memory of such "
                     "an image by file descriptor");

  // Emitted once the nodes are gone and before the device can be: the images
  // go in between. Once is enough -- the next scene graph gets a Device of
  // its own.
  auto connection = std::make_shared<QMetaObject::Connection>();
  *connection =
      QObject::connect(window, &QQuickWindow::sceneGraphInvalidated,
                       [connection, lost = std::weak_ptr<Device>(device)] {
                         if (auto device = lost.lock())
                           device->invalidate();
                         QObject::disconnect(*connection);
                       });
  return device;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &device,
                             const QSize &pixelSize) {
  if (!device || pixelSize.isEmpty() || engineRefused)
    return nullptr;

  PhGpuSharedSwapchain::Desc desc;
  desc.width = static_cast<uint32_t>(pixelSize.width());
  desc.height = static_cast<uint32_t>(pixelSize.height());
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget;

  std::shared_ptr<PhSharedFrameSurface> surface(new PhSharedFrameSurface);
  surface->_impl->size = pixelSize;
  surface->_impl->device = device;
  std::vector<int> descriptors;
  const auto closeDescriptors = [](const std::vector<int> &opened) {
    for (int descriptor : opened)
      close(descriptor);
  };

  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
    // Never given a layout on this device: the image rests in the one the
    // engine leaves it in, where a shader reads it, and that is where Qt is
    // told it is (createTexture).
    Image image;
    PhGpuExternalTexture external;
    if (!device->makeImage(desc.width, desc.height, image, external)) {
      closeDescriptors(descriptors);
      return nullptr; // the images made so far go with the surface
    }
    surface->_impl->images.push_back(image);
    descriptors.push_back(static_cast<int>(external.handle));
    desc.textures.push_back(external);
  }

  // The descriptors stay open as long as anyone holds the swapchain: the
  // runtime opens them when it gets to the request, which may be after this
  // surface has been replaced by one of another size.
  surface->_impl->swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc), [descriptors = std::move(descriptors),
                        closeDescriptors] { closeDescriptors(descriptors); });
  return surface;
}

QSGTexture *PhSharedFrameSurface::createTexture(int index, QQuickWindow *window,
                                                bool hasAlpha) const {
  if (!window || index < 0 ||
      static_cast<size_t>(index) >= _impl->images.size())
    return nullptr;
  // An image is only any use to the device it is on: every window draws with
  // a VkDevice of its own, and this one may have been made for another.
  if (_impl->device->lost() || vulkanDeviceOf(window) != _impl->device->device)
    return nullptr;
  // Qt is told the image is already where a shader reads it, so it issues no
  // transition of its own -- one out of a layout it had not been given on
  // this device would be free to discard the picture.
  return QNativeInterface::QSGVulkanTexture::fromNative(
      _impl->images[index].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      window, _impl->size,
      hasAlpha ? QQuickWindow::TextureHasAlphaChannel
               : QQuickWindow::CreateTextureOptions{});
}

void PhSharedFrameSurface::useEngineAdapter() {
  if (QQuickWindow::graphicsApi() != QSGRendererInterface::Vulkan)
    return;

  // Qt creates its instance and its device with the extensions it needs
  // itself, and with the ones named here.
  requestExtensions("QT_VULKAN_INSTANCE_EXTENSIONS", kInstanceExtensions);
  requestExtensions("QT_VULKAN_DEVICE_EXTENSIONS", kDeviceExtensions);

  if (qEnvironmentVariableIsSet("QT_VK_PHYSICAL_DEVICE_INDEX"))
    return;
  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  PhGpuDevice *engineDevice = gpu ? gpu->getDevice() : nullptr;
  const PhGpuAdapterId engineAdapter =
      engineDevice ? engineDevice->adapterId() : PhGpuAdapterId{};
  if (!engineAdapter.isValid())
    return;

  // Qt takes the first physical device unless told which. They come in the
  // same order to every instance of the process, so one of our own will do
  // for finding where the engine's is.
  QVulkanInstance instance;
  instance.setApiVersion(QVersionNumber(1, 1));
  if (!instance.create())
    return;
  QVulkanFunctions *functions = instance.functions();
  uint32_t count = 0;
  functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &count, nullptr);
  std::vector<VkPhysicalDevice> physicalDevices(count);
  functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &count,
                                        physicalDevices.data());
  for (uint32_t index = 0; index < count; ++index) {
    if (adapterIdOf(&instance, physicalDevices[index]) != engineAdapter)
      continue;
    if (index != 0) {
      qputenv("QT_VK_PHYSICAL_DEVICE_INDEX", QByteArray::number(index));
      PH_LOG_INFO("Editor draws on GPU {} ({}), the one the engine is on",
                  index, engineDevice->getDeviceName());
    }
    return;
  }
}

#elif defined(Q_OS_MACOS) && defined(__OBJC__)
// Metal is spoken in Objective-C: on macOS this file is compiled as
// Objective-C++, with reference counting left to the compiler (see the
// editor's CMakeLists).
#include <QtQuick/qsgtexture_platform.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>

namespace {

// What Metal shares is not a texture but the memory under one: a surface,
// which each device makes a texture of its own in. Core Video makes the
// surface, as a pixel buffer, since that is what SDL opens.
//
// ⚠️ It makes no surface of red-first 32-bit pixels: blue-first is the one
// there is. But Metal takes what a texture's channels are from whoever makes
// the texture, not from the surface, so both sides say RGBA8 -- as every
// picture the engine draws is -- and red comes first to both.
constexpr OSType kSurfaceFormat = kCVPixelFormatType_32BGRA;
constexpr MTLPixelFormat kFormat = MTLPixelFormatRGBA8Unorm;

id<MTLDevice> metalDeviceOf(QQuickWindow *window) {
  QSGRendererInterface *renderer =
      window ? window->rendererInterface() : nullptr;
  if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Metal)
    return nil;
  return (__bridge id<MTLDevice>)renderer->getResource(
      window, QSGRendererInterface::DeviceResource);
}

// A texture in a surface is the device's as much as the CPU's. Which of the
// two modes says so depends on whether the two have one memory between them:
// they do on Apple's own GPUs, and not on the ones an Intel Mac has.
MTLStorageMode surfaceStorageMode(id<MTLDevice> device) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  return device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
#pragma clang diagnostic pop
}

} // namespace

// Like a Direct3D device, kept alive by being held.
class PhSharedFrameSurface::Device {
public:
  id<MTLDevice> metal = nil;
};

struct PhSharedFrameSurface::Impl {
  QSize size;
  // Ours as Qt's device sees them. The engine makes textures of its own in
  // the same surfaces, by the pixel buffers the swapchain carries.
  std::vector<id<MTLTexture>> textures;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *window) {
  if (!window || !PhGpuTexture::supportsExternal())
    return nullptr;
  // The way back to pixels, for telling a fault in the sharing from one in
  // what is drawn.
  if (qEnvironmentVariable("PH_SHARED_VIEW_TEXTURES") == QLatin1String("0"))
    return nullptr;
  id<MTLDevice> metal = metalDeviceOf(window);
  if (!metal)
    return nullptr;
  auto device = std::make_shared<Device>();
  device->metal = metal;
  return device;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &device,
                             const QSize &pixelSize) {
  if (!device || !device->metal || pixelSize.isEmpty() || engineRefused)
    return nullptr;

  PhGpuSharedSwapchain::Desc desc;
  desc.width = static_cast<uint32_t>(pixelSize.width());
  desc.height = static_cast<uint32_t>(pixelSize.height());
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget;

  std::vector<id<MTLTexture>> textures;
  std::vector<CVPixelBufferRef> buffers;
  const auto releaseBuffers = [](const std::vector<CVPixelBufferRef> &made) {
    for (CVPixelBufferRef buffer : made)
      CVPixelBufferRelease(buffer);
  };

  // Any thread, so possibly one with nowhere for Objective-C's temporaries
  // to go.
  @autoreleasepool {
    NSDictionary *attributes = @{
      (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey : @{},
      (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey : @YES,
    };
    // What Qt does with them: the scene graph only ever reads one. Drawing
    // into them is the engine's, and its own textures say so.
    MTLTextureDescriptor *textureDesc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kFormat
                                                           width:desc.width
                                                          height:desc.height
                                                       mipmapped:NO];
    textureDesc.usage = MTLTextureUsageShaderRead;
    textureDesc.storageMode = surfaceStorageMode(device->metal);

    for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
      CVPixelBufferRef buffer = nullptr;
      if (CVPixelBufferCreate(kCFAllocatorDefault, desc.width, desc.height,
                              kSurfaceFormat,
                              (__bridge CFDictionaryRef)attributes,
                              &buffer) != kCVReturnSuccess ||
          !buffer) {
        releaseBuffers(buffers);
        return nullptr;
      }
      buffers.push_back(buffer);
      id<MTLTexture> texture =
          [device->metal newTextureWithDescriptor:textureDesc
                                        iosurface:CVPixelBufferGetIOSurface(
                                                      buffer)
                                            plane:0];
      if (!texture) {
        releaseBuffers(buffers);
        return nullptr;
      }
      textures.push_back(texture);
      desc.textures.push_back({PhGpuExternalTexture::Kind::MetalPixelBuffer,
                               reinterpret_cast<uintptr_t>(buffer)});
    }
  }

  std::shared_ptr<PhSharedFrameSurface> surface(new PhSharedFrameSurface);
  surface->_impl->size = pixelSize;
  surface->_impl->textures = std::move(textures);
  // The pixel buffers are kept as long as anyone holds the swapchain: the
  // runtime opens them when it gets to the request, which may be after this
  // surface has been replaced by one of another size.
  surface->_impl->swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc), [buffers = std::move(buffers), releaseBuffers] {
        releaseBuffers(buffers);
      });
  return surface;
}

QSGTexture *PhSharedFrameSurface::createTexture(int index, QQuickWindow *window,
                                                bool hasAlpha) const {
  if (!window || index < 0 ||
      static_cast<size_t>(index) >= _impl->textures.size())
    return nullptr;
  // A texture is only any use to the device it is on. Every window draws with
  // the system's default one, as things are: this is for the day one does not.
  id<MTLTexture> texture = _impl->textures[index];
  if (metalDeviceOf(window) != texture.device)
    return nullptr;
  // Metal has no state for a texture to be in: there is nothing to tell Qt
  // but which texture it is.
  return QNativeInterface::QSGMetalTexture::fromNative(
      texture, window, _impl->size,
      hasAlpha ? QQuickWindow::TextureHasAlphaChannel
               : QQuickWindow::CreateTextureOptions{});
}

// Nothing to arrange. A surface is opened by whichever device is handed it,
// another GPU's included, and both sides take the system's default one.
void PhSharedFrameSurface::useEngineAdapter() {}

#else

class PhSharedFrameSurface::Device {};

struct PhSharedFrameSurface::Impl {
  QSize size;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *) {
  return nullptr;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &, const QSize &) {
  return nullptr;
}

QSGTexture *PhSharedFrameSurface::createTexture(int, QQuickWindow *,
                                                bool) const {
  return nullptr;
}

void PhSharedFrameSurface::useEngineAdapter() {}

#endif

PhSharedFrameSurface::PhSharedFrameSurface()
    : _impl(std::make_unique<Impl>()) {}

PhSharedFrameSurface::~PhSharedFrameSurface() = default;

const QSize &PhSharedFrameSurface::size() const { return _impl->size; }

const std::shared_ptr<PhGpuSharedSwapchain> &
PhSharedFrameSurface::swapchain() const {
  return _impl->swapchain;
}

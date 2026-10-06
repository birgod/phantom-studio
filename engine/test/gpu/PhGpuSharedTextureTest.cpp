#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuSampler.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuSharedSwapchain.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhPremultipliedBlit.hpp>
#include <PhScene3d.hpp>
#include <PhSceneRuntime.hpp>
#include <chrono>
#include <cstring>
#include <gtest/gtest.h>
#include <memory>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>
#elif defined(PH_TEST_METAL)
// Metal is spoken in Objective-C: on macOS this file is compiled as
// Objective-C++, with reference counting left to the compiler.
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#elif defined(PH_TEST_VULKAN)
#include <unistd.h>
#include <vulkan/vulkan.h>
#endif

// The second user of the engine's GPU these tests need is made with the
// graphics API itself, so there is one per API the engine's device can be
// shared through: Direct3D 12 on Windows, Metal on macOS, Vulkan where its
// headers are.
#if defined(_WIN32) || defined(PH_TEST_METAL) || defined(PH_TEST_VULKAN)
#define PH_TEST_NATIVE_DEVICE 1
#endif

// Textures two GPU devices share: who may touch which when, and that what one
// side draws is what the other sees.
namespace {

PhGpuSharedSwapchain::Desc descOf(uint32_t count) {
  PhGpuSharedSwapchain::Desc desc;
  desc.width = 8;
  desc.height = 8;
  // The protocol never opens them: any handle will do.
  for (uint32_t i = 0; i < count; ++i)
    desc.textures.push_back({PhGpuExternalTexture::Kind::D3D12Handle,
                             static_cast<uintptr_t>(i + 1)});
  return desc;
}

} // namespace

TEST(PhGpuSharedSwapchain, NothingIsShownBeforeAPictureIsPublished) {
  PhGpuSharedSwapchain chain(descOf(4));
  EXPECT_EQ(chain.acquireForRead().index, -1);

  const int drawn = chain.acquireForWrite();
  ASSERT_GE(drawn, 0);
  // Being drawn is not published.
  EXPECT_EQ(chain.acquireForRead().index, -1);

  chain.publish(drawn, 7);
  const auto shown = chain.acquireForRead();
  EXPECT_EQ(shown.index, drawn);
  EXPECT_EQ(shown.frameIndex, 7u);
  EXPECT_TRUE(shown.changed);

  // Nothing newer: the same picture stays up.
  const auto again = chain.acquireForRead();
  EXPECT_EQ(again.index, drawn);
  EXPECT_FALSE(again.changed);
}

// The point of the whole class: the producer is never handed a texture the
// consumer's GPU may still be reading.
TEST(PhGpuSharedSwapchain, ShownTextureIsNotDrawnUntilAFrameAfterItLeft) {
  PhGpuSharedSwapchain chain(descOf(4));

  const int a = chain.acquireForWrite();
  chain.publish(a, 1);
  ASSERT_EQ(chain.acquireForRead().index, a); // frame 1 samples a

  const int b = chain.acquireForWrite();
  ASSERT_NE(b, a) << "the texture on screen was handed out to be drawn";
  chain.publish(b, 2);
  ASSERT_EQ(chain.acquireForRead().index, b); // frame 2 samples b

  // Frame 1 may still be in the consumer's queue: a is not free yet.
  std::vector<int> taken;
  for (int index = chain.acquireForWrite(); index >= 0;
       index = chain.acquireForWrite())
    taken.push_back(index);
  for (int index : taken) {
    EXPECT_NE(index, a)
        << "drawn while the frame that sampled it was in flight";
    EXPECT_NE(index, b) << "the texture on screen was handed out to be drawn";
    chain.cancelWrite(index);
  }

  // Frame 3 begins: frame 1 has left the queue, and a with it.
  ASSERT_EQ(chain.acquireForRead().index, b);
  bool freed = false;
  for (int index = chain.acquireForWrite(); index >= 0;
       index = chain.acquireForWrite())
    freed |= index == a;
  EXPECT_TRUE(freed);
}

TEST(PhGpuSharedSwapchain, APictureNeverTakenIsReplacedAndItsTextureFreed) {
  PhGpuSharedSwapchain chain(descOf(4));
  const int first = chain.acquireForWrite();
  chain.publish(first, 1);
  const int second = chain.acquireForWrite();
  chain.publish(second, 2);

  const auto shown = chain.acquireForRead();
  EXPECT_EQ(shown.index, second);
  EXPECT_EQ(shown.frameIndex, 2u);

  // The consumer never saw `first`, so it is free at once.
  bool freed = false;
  for (int index = chain.acquireForWrite(); index >= 0;
       index = chain.acquireForWrite())
    freed |= index == first;
  EXPECT_TRUE(freed);
}

// A view that is hidden stops taking pictures. The runtime must be able to go
// on drawing regardless: it never waits for a view.
TEST(PhGpuSharedSwapchain, ProducerNeverRunsOutWhileTheConsumerStalls) {
  PhGpuSharedSwapchain chain(descOf(PhGpuSharedSwapchain::kTextureCount));
  int index = chain.acquireForWrite();
  chain.publish(index, 1);
  const int onScreen = chain.acquireForRead().index;
  index = chain.acquireForWrite();
  chain.publish(index, 2);
  chain.acquireForRead(); // one retiring, one shown

  for (uint64_t frame = 3; frame < 200; ++frame) {
    index = chain.acquireForWrite();
    ASSERT_GE(index, 0) << "ran out at frame " << frame;
    chain.publish(index, frame);
  }
  (void)onScreen;
}

TEST(PhGpuSharedSwapchain, OnlyATextureBeingDrawnCanBePublishedOrCancelled) {
  PhGpuSharedSwapchain chain(descOf(4));
  chain.publish(2, 1); // never acquired
  EXPECT_EQ(chain.acquireForRead().index, -1);
  chain.publish(99, 1);
  chain.cancelWrite(-1);
  EXPECT_EQ(chain.acquireForRead().index, -1);

  const int index = chain.acquireForWrite();
  chain.cancelWrite(index);
  EXPECT_EQ(chain.acquireForWrite(), index)
      << "a cancelled write is free again";
}

TEST(PhGpuSharedSwapchain, ReleaseRunsWhenTheLastReferenceGoes) {
  int released = 0;
  auto chain =
      std::make_shared<PhGpuSharedSwapchain>(descOf(4), [&] { ++released; });
  auto other = chain;
  chain.reset();
  EXPECT_EQ(released, 0) << "the producer still holds it";
  other.reset();
  EXPECT_EQ(released, 1);
}

TEST(PhGpuSharedSwapchain, RejectionIsSeenByTheOtherSide) {
  PhGpuSharedSwapchain chain(descOf(4));
  EXPECT_FALSE(chain.rejected());
  chain.reject();
  EXPECT_TRUE(chain.rejected());
}

#if defined(_WIN32)

namespace {

using Microsoft::WRL::ComPtr;

// A second user of the engine's GPU, the way an editor's own renderer is one:
// it makes the textures to share, and reads them back to see what was drawn.
class NativeDevice {
public:
  // The driver of the engine whose device this is a second user of.
  static constexpr const char *kDriver = "direct3d12";

  // A texture both devices can use, and the handle the engine opens it by.
  struct Texture {
    ComPtr<ID3D12Resource> resource;
    HANDLE handle = nullptr;
    PhGpuExternalTexture external;

    ~Texture() { closeHandle(); }
    // The engine does not keep the handle: once it has opened the texture, or
    // will not any more, it can go.
    void closeHandle() {
      if (handle)
        CloseHandle(handle);
      handle = nullptr;
    }
  };

  // A handle nothing is behind.
  PhGpuExternalTexture unopenable(uintptr_t number) const {
    return {PhGpuExternalTexture::Kind::D3D12Handle, number};
  }

  bool init(PhGpuDevice &) {
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
      return false;
    // The adapter the engine's Direct3D 12 device is on.
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapterByGpuPreference(
            0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))))
      return false;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                 IID_PPV_ARGS(&_device))))
      return false;
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(
            _device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&_queue))) ||
        FAILED(_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                               IID_PPV_ARGS(&_allocator))) ||
        FAILED(_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          _allocator.Get(), nullptr,
                                          IID_PPV_ARGS(&_list))) ||
        FAILED(_device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                    IID_PPV_ARGS(&_fence))))
      return false;
    _list->Close();
    _event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    return _event != nullptr;
  }

  ~NativeDevice() {
    if (_event)
      CloseHandle(_event);
  }

  // Resting in the COMMON state.
  std::unique_ptr<Texture> createShared(uint32_t width, uint32_t height) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    auto shared = std::make_unique<Texture>();
    if (FAILED(_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON,
            nullptr, IID_PPV_ARGS(&shared->resource))))
      return nullptr;
    if (FAILED(_device->CreateSharedHandle(shared->resource.Get(), nullptr,
                                           GENERIC_ALL, nullptr,
                                           &shared->handle)))
      return nullptr;
    shared->external = {PhGpuExternalTexture::Kind::D3D12Handle,
                        reinterpret_cast<uintptr_t>(shared->handle)};
    return shared;
  }

  // RGBA8 pixels of `shared`, row after row.
  std::vector<uint8_t> read(const Texture &shared) {
    ID3D12Resource *texture = shared.resource.Get();
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total = 0;
    _device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr,
                                   &total);

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bufferDesc{};
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width = total;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> buffer;
    _device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                     IID_PPV_ARGS(&buffer));

    _allocator->Reset();
    _list->Reset(_allocator.Get(), nullptr);
    transition(texture, D3D12_RESOURCE_STATE_COMMON,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = texture;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource = buffer.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = footprint;
    _list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    transition(texture, D3D12_RESOURCE_STATE_COPY_SOURCE,
               D3D12_RESOURCE_STATE_COMMON);
    _list->Close();
    ID3D12CommandList *lists[] = {_list.Get()};
    _queue->ExecuteCommandLists(1, lists);
    _queue->Signal(_fence.Get(), ++_fenceValue);
    _fence->SetEventOnCompletion(_fenceValue, _event);
    WaitForSingleObject(_event, INFINITE);

    const uint32_t width = static_cast<uint32_t>(desc.Width);
    std::vector<uint8_t> pixels(width * desc.Height * 4);
    uint8_t *mapped = nullptr;
    buffer->Map(0, nullptr, reinterpret_cast<void **>(&mapped));
    for (uint32_t y = 0; y < desc.Height; ++y)
      std::memcpy(&pixels[y * width * 4],
                  mapped + footprint.Offset + y * footprint.Footprint.RowPitch,
                  width * 4);
    buffer->Unmap(0, nullptr);
    return pixels;
  }

private:
  void transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from,
                  D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = from;
    barrier.Transition.StateAfter = to;
    _list->ResourceBarrier(1, &barrier);
  }

  ComPtr<ID3D12Device> _device;
  ComPtr<ID3D12CommandQueue> _queue;
  ComPtr<ID3D12CommandAllocator> _allocator;
  ComPtr<ID3D12GraphicsCommandList> _list;
  ComPtr<ID3D12Fence> _fence;
  UINT64 _fenceValue = 0;
  HANDLE _event = nullptr;
};

} // namespace

#elif defined(PH_TEST_METAL)

namespace {

// A second user of the engine's GPU, the way an editor's own renderer is one:
// it makes the textures to share, and reads them back to see what was drawn.
class NativeDevice {
public:
  // The driver of the engine whose device this is a second user of.
  static constexpr const char *kDriver = "metal";

  // A texture both devices can use. What they share is the surface it is in:
  // the pixel buffer is that surface as the engine is handed it, and the
  // texture is the same surface as this device sees it.
  struct Texture {
    CVPixelBufferRef buffer = nullptr;
    id<MTLTexture> texture = nil;
    PhGpuExternalTexture external;

    ~Texture() { closeHandle(); }
    // The engine does not keep the pixel buffer: once it has opened the
    // texture, or will not any more, it can go. The surface stays, held by
    // the textures in it.
    void closeHandle() {
      CVPixelBufferRelease(buffer);
      buffer = nullptr;
    }
  };

  // A pixel buffer with no surface behind it: its pixels are ordinary memory,
  // which no texture can be in. Kept until the device goes, as a handle
  // nothing is behind needs no keeping.
  PhGpuExternalTexture unopenable(uintptr_t) {
    CVPixelBufferRef buffer = nullptr;
    CVPixelBufferCreate(kCFAllocatorDefault, 64, 48, kCVPixelFormatType_32BGRA,
                        nullptr, &buffer);
    _surfaceless.push_back(buffer);
    return {PhGpuExternalTexture::Kind::MetalPixelBuffer,
            reinterpret_cast<uintptr_t>(buffer)};
  }

  // The system's default device, which is the one the engine's driver takes
  // too, with a queue of its own: nothing orders its work against the
  // engine's.
  bool init(PhGpuDevice &) {
    _device = MTLCreateSystemDefaultDevice();
    _queue = [_device newCommandQueue];
    return _device != nil && _queue != nil;
  }

  ~NativeDevice() {
    for (CVPixelBufferRef buffer : _surfaceless)
      CVPixelBufferRelease(buffer);
  }

  // Blue-first to Core Video, which makes no surface of red-first pixels, and
  // RGBA8 to both devices: what a texture's channels are is said by whoever
  // makes the texture, not by the surface.
  std::unique_ptr<Texture> createShared(uint32_t width, uint32_t height) {
    @autoreleasepool {
      auto shared = std::make_unique<Texture>();
      NSDictionary *attributes = @{
        (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey : @{},
        (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey : @YES,
      };
      if (CVPixelBufferCreate(kCFAllocatorDefault, width, height,
                              kCVPixelFormatType_32BGRA,
                              (__bridge CFDictionaryRef)attributes,
                              &shared->buffer) != kCVReturnSuccess)
        return nullptr;

      MTLTextureDescriptor *descriptor = [MTLTextureDescriptor
          texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                       width:width
                                      height:height
                                   mipmapped:NO];
      descriptor.usage = MTLTextureUsageShaderRead;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      descriptor.storageMode = _device.hasUnifiedMemory ? MTLStorageModeShared
                                                        : MTLStorageModeManaged;
#pragma clang diagnostic pop
      shared->texture =
          [_device newTextureWithDescriptor:descriptor
                                  iosurface:CVPixelBufferGetIOSurface(
                                                shared->buffer)
                                      plane:0];
      if (!shared->texture)
        return nullptr;
      shared->external = {PhGpuExternalTexture::Kind::MetalPixelBuffer,
                          reinterpret_cast<uintptr_t>(shared->buffer)};
      return shared;
    }
  }

  // RGBA8 pixels of `shared`, row after row: read on the GPU through this
  // device's own texture, as whoever shows it would.
  std::vector<uint8_t> read(const Texture &shared) {
    @autoreleasepool {
      const NSUInteger width = shared.texture.width;
      const NSUInteger height = shared.texture.height;
      const NSUInteger bytes = width * height * 4;
      id<MTLBuffer> buffer =
          [_device newBufferWithLength:bytes
                               options:MTLResourceStorageModeShared];
      id<MTLCommandBuffer> commands = [_queue commandBuffer];
      id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
      [blit copyFromTexture:shared.texture
                       sourceSlice:0
                       sourceLevel:0
                      sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake(width, height, 1)
                          toBuffer:buffer
                 destinationOffset:0
            destinationBytesPerRow:width * 4
          destinationBytesPerImage:bytes];
      [blit endEncoding];
      [commands commit];
      [commands waitUntilCompleted];

      const auto *pixels = static_cast<const uint8_t *>(buffer.contents);
      return {pixels, pixels + bytes};
    }
  }

private:
  id<MTLDevice> _device = nil;
  id<MTLCommandQueue> _queue = nil;
  std::vector<CVPixelBufferRef> _surfaceless;
};

} // namespace

#elif defined(PH_TEST_VULKAN)

namespace {

// A second user of the engine's GPU, the way an editor's own renderer is one:
// it makes the textures to share, and reads them back to see what was drawn.
class NativeDevice {
public:
  // The driver of the engine whose device this is a second user of.
  static constexpr const char *kDriver = "vulkan";

  // A texture both devices can use, and the descriptor of its memory the
  // engine opens it by.
  struct Texture {
    NativeDevice *owner = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    int fd = -1;
    uint32_t width = 0;
    uint32_t height = 0;
    PhGpuExternalTexture external;

    ~Texture() {
      closeHandle();
      if (image)
        vkDestroyImage(owner->_device, image, nullptr);
      if (memory)
        vkFreeMemory(owner->_device, memory, nullptr);
    }
    // The engine does not keep the descriptor: once it has opened the texture,
    // or will not any more, it can go.
    void closeHandle() {
      if (fd >= 0)
        close(fd);
      fd = -1;
    }
  };

  // A descriptor nothing is behind, said to be of this device's memory.
  PhGpuExternalTexture unopenable(uintptr_t number) const {
    PhGpuExternalTexture external;
    external.kind = PhGpuExternalTexture::Kind::VulkanFd;
    external.handle = number;
    external.adapter = _adapter;
    return external;
  }

  // Another device on the GPU `engine` is on: memory is only shared within
  // one physical device.
  bool init(PhGpuDevice &engine) {
    _adapter = engine.adapterId();
    if (!_adapter.isValid())
      return false;

    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    // What sharing memory needs is all core from here on, the descriptor
    // extension apart.
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &application;
    if (vkCreateInstance(&instanceInfo, nullptr, &_instance) != VK_SUCCESS)
      return false;

    uint32_t count = 0;
    vkEnumeratePhysicalDevices(_instance, &count, nullptr);
    std::vector<VkPhysicalDevice> physicalDevices(count);
    vkEnumeratePhysicalDevices(_instance, &count, physicalDevices.data());
    for (VkPhysicalDevice candidate : physicalDevices) {
      VkPhysicalDeviceProperties properties{};
      vkGetPhysicalDeviceProperties(candidate, &properties);
      if (properties.apiVersion < VK_API_VERSION_1_1)
        continue;
      VkPhysicalDeviceIDProperties id{
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
      VkPhysicalDeviceProperties2 properties2{
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
      vkGetPhysicalDeviceProperties2(candidate, &properties2);
      if (std::memcmp(id.deviceUUID, _adapter.device.data(), VK_UUID_SIZE) ==
              0 &&
          std::memcmp(id.driverUUID, _adapter.driver.data(), VK_UUID_SIZE) == 0)
        _physicalDevice = candidate;
    }
    if (!_physicalDevice)
      return false;

    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(_physicalDevice, &familyCount,
                                             nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(_physicalDevice, &familyCount,
                                             families.data());
    uint32_t family = familyCount;
    for (uint32_t i = 0; i < familyCount && family == familyCount; ++i)
      if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
        family = i;
    if (family == familyCount)
      return false;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = family;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    const char *extensions[] = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = extensions;
    if (vkCreateDevice(_physicalDevice, &deviceInfo, nullptr, &_device) !=
        VK_SUCCESS)
      return false;
    vkGetDeviceQueue(_device, family, 0, &_queue);
    _getMemoryFd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
        vkGetDeviceProcAddr(_device, "vkGetMemoryFdKHR"));

    VkCommandPoolCreateInfo poolInfo{
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = family;
    VkCommandBufferAllocateInfo commandInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (!_getMemoryFd ||
        vkCreateCommandPool(_device, &poolInfo, nullptr, &_pool) != VK_SUCCESS)
      return false;
    commandInfo.commandPool = _pool;
    return vkAllocateCommandBuffers(_device, &commandInfo, &_commands) ==
               VK_SUCCESS &&
           vkCreateFence(_device, &fenceInfo, nullptr, &_fence) == VK_SUCCESS;
  }

  ~NativeDevice() {
    if (_device) {
      vkDeviceWaitIdle(_device);
      if (_fence)
        vkDestroyFence(_device, _fence, nullptr);
      if (_pool)
        vkDestroyCommandPool(_device, _pool, nullptr);
      vkDestroyDevice(_device, nullptr);
    }
    if (_instance)
      vkDestroyInstance(_instance, nullptr);
  }

  // Made the way SDL makes the image of a texture that is sampled and drawn
  // into: the engine opens the memory with an image of its own, and the two
  // have to be the same image. Never given a layout on this device: it rests
  // in the one the engine leaves it in, where a shader reads it.
  std::unique_ptr<Texture> createShared(uint32_t width, uint32_t height) {
    auto shared = std::make_unique<Texture>();
    shared->owner = this;
    shared->width = width;
    shared->height = height;

    VkExternalMemoryImageCreateInfo externalInfo{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                &externalInfo};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage =
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(_device, &imageInfo, nullptr, &shared->image) !=
        VK_SUCCESS)
      return nullptr;

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(_device, shared->image, &requirements);
    const uint32_t memoryType = memoryTypeFor(
        requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == VK_MAX_MEMORY_TYPES)
      return nullptr;
    VkMemoryDedicatedAllocateInfo dedicatedInfo{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicatedInfo.image = shared->image;
    VkExportMemoryAllocateInfo exportInfo{
        VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicatedInfo};
    exportInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                      &exportInfo};
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(_device, &allocateInfo, nullptr, &shared->memory) !=
            VK_SUCCESS ||
        vkBindImageMemory(_device, shared->image, shared->memory, 0) !=
            VK_SUCCESS)
      return nullptr;

    VkMemoryGetFdInfoKHR fdInfo{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    fdInfo.memory = shared->memory;
    fdInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    if (_getMemoryFd(_device, &fdInfo, &shared->fd) != VK_SUCCESS)
      return nullptr;

    shared->external.kind = PhGpuExternalTexture::Kind::VulkanFd;
    shared->external.handle = static_cast<uintptr_t>(shared->fd);
    shared->external.adapter = _adapter;
    shared->external.memorySize = requirements.size;
    shared->external.memoryType = memoryType;
    return shared;
  }

  // RGBA8 pixels of `shared`, row after row.
  std::vector<uint8_t> read(const Texture &shared) {
    const VkDeviceSize bytes = VkDeviceSize(shared.width) * shared.height * 4;
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = bytes;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    vkCreateBuffer(_device, &bufferInfo, nullptr, &buffer);
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(_device, buffer, &requirements);
    VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryTypeFor(
        requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    vkAllocateMemory(_device, &allocateInfo, nullptr, &memory);
    vkBindBufferMemory(_device, buffer, memory, 0);

    VkCommandBufferBeginInfo beginInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(_commands, &beginInfo);
    // Out of the layout it rests in and back, as whoever shows it would.
    transition(shared.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {shared.width, shared.height, 1};
    vkCmdCopyImageToBuffer(_commands, shared.image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1,
                           &region);
    transition(shared.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vkEndCommandBuffer(_commands);

    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &_commands;
    vkResetFences(_device, 1, &_fence);
    vkQueueSubmit(_queue, 1, &submitInfo, _fence);
    vkWaitForFences(_device, 1, &_fence, VK_TRUE, UINT64_MAX);

    std::vector<uint8_t> pixels(bytes);
    void *mapped = nullptr;
    vkMapMemory(_device, memory, 0, bytes, 0, &mapped);
    std::memcpy(pixels.data(), mapped, bytes);
    vkUnmapMemory(_device, memory);
    vkDestroyBuffer(_device, buffer, nullptr);
    vkFreeMemory(_device, memory, nullptr);
    return pixels;
  }

private:
  // The first memory type among `bits` with all of `flags`: for the image,
  // the rule SDL opens the memory by when it is not told the type.
  uint32_t memoryTypeFor(uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(_physicalDevice, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
      if ((bits & (1u << i)) &&
          (properties.memoryTypes[i].propertyFlags & flags) == flags)
        return i;
    return VK_MAX_MEMORY_TYPES;
  }

  void transition(VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(_commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
  }

  PhGpuAdapterId _adapter;
  VkInstance _instance = VK_NULL_HANDLE;
  VkPhysicalDevice _physicalDevice = VK_NULL_HANDLE;
  VkDevice _device = VK_NULL_HANDLE;
  VkQueue _queue = VK_NULL_HANDLE;
  VkCommandPool _pool = VK_NULL_HANDLE;
  VkCommandBuffer _commands = VK_NULL_HANDLE;
  VkFence _fence = VK_NULL_HANDLE;
  PFN_vkGetMemoryFdKHR _getMemoryFd = nullptr;
};

} // namespace

#endif

#if defined(PH_TEST_NATIVE_DEVICE)

namespace {

// What a view brings to be drawn into: the textures, as the view's own device
// has them, and the swapchain that names them to the engine.
struct ViewTextures {
  std::shared_ptr<std::vector<std::unique_ptr<NativeDevice::Texture>>> textures;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;

  const NativeDevice::Texture &at(int index) const {
    return *(*textures)[index];
  }

  static ViewTextures create(NativeDevice &native, uint32_t width,
                             uint32_t height) {
    ViewTextures view;
    view.textures =
        std::make_shared<std::vector<std::unique_ptr<NativeDevice::Texture>>>();
    PhGpuSharedSwapchain::Desc desc;
    desc.width = width;
    desc.height = height;
    for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
      auto texture = native.createShared(width, height);
      if (!texture)
        return {};
      desc.textures.push_back(texture->external);
      view.textures->push_back(std::move(texture));
    }
    // The handles stay open as long as anyone holds the swapchain: the engine
    // opens them whenever it gets to it.
    view.swapchain = std::make_shared<PhGpuSharedSwapchain>(
        std::move(desc), [textures = view.textures] {
          for (auto &texture : *textures)
            texture->closeHandle();
        });
    return view;
  }
};

class PhGpuSharedTexture : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    if (!PhGpuTexture::supportsExternal())
      GTEST_SKIP() << "built against an SDL without external textures";
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    _device = gs ? gs->getDevice() : nullptr;
    if (!_device || _device->getDriverName() != NativeDevice::kDriver)
      GTEST_SKIP() << "not on the " << NativeDevice::kDriver << " driver";
    // After the engine's, and on its GPU: a texture is shared within one.
    if (!_native.init(*_device))
      GTEST_SKIP() << "no device of our own on the engine's GPU";
  }

  PhGpuDevice *_device = nullptr;
  NativeDevice _native;
};
bool PhGpuSharedTexture::_engineReady = false;

PhImage patternImage(int width, int height, uint8_t seed) {
  PhImage image;
  image.resize(width, height, PhImage::Format::RGBA8);
  uint8_t *pixels = image.data();
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      uint8_t *pixel = pixels + (y * width + x) * 4;
      pixel[0] = static_cast<uint8_t>(x * 3 + seed);
      pixel[1] = static_cast<uint8_t>(y * 5 + seed * 7);
      pixel[2] = static_cast<uint8_t>((x ^ y) + seed);
      pixel[3] = 255;
    }
  return image;
}

std::vector<uint8_t> bytesOf(const PhImage &image) {
  return {image.data(), image.data() + image.totalBytes()};
}

// A scene with nothing in it but a camera: every pixel is the clear colour.
std::shared_ptr<PhScene3d> emptyScene(std::string &cameraId) {
  auto scene = std::make_shared<PhScene3d>();
  auto *cameraNode = new PhNode3d("Camera");
  scene->getRootNode()->addChild(cameraNode);
  cameraNode->transform().setPosition({0.0f, 0.0f, 5.0f});
  cameraNode->transform().lookAt(PhVector3f::Zero());
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(60.0f, 1.0f, 0.1f, 100.0f);
  cameraId = camera->getId();
  cameraNode->addComponent(camera);
  return scene;
}

PhSceneRenderRequest viewRequest(const std::string &cameraId, int width,
                                 int height) {
  PhSceneRenderRequest request;
  request.viewportId = 1;
  request.width = width;
  request.height = height;
  request.cameraId = cameraId;
  // No grid or gizmos: the picture is the clear colour and nothing else.
  request.editorView = false;
  request.enabled = true;
  request.clearColor = PhColor(0.0f, 0.0f, 1.0f, 1.0f);
  return request;
}

// Steps the runtime until it publishes a frame other than `previous`.
std::shared_ptr<const PhSceneRenderFrame>
nextFrame(PhSceneRuntime &runtime,
          const std::shared_ptr<const PhSceneRenderFrame> &previous) {
  for (int i = 0; i < 200; ++i) {
    runtime.update();
    auto frame = runtime.latestFrame(1);
    if (frame && (!previous || frame->frameIndex != previous->frameIndex))
      return frame;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return nullptr;
}

} // namespace

TEST_F(PhGpuSharedTexture, ExternalTextureIsTheMemoryItsMakerHas) {
  auto made = _native.createShared(64, 48);
  ASSERT_NE(made, nullptr);

  auto texture = _device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::Sampler |
                    PhGpuTextureUsage::ColorTarget);
  texture->setSize(64, 48);
  texture->setExternal(made->external);
  ASSERT_TRUE(texture->create());
  EXPECT_TRUE(texture->isExternal());
  // Not kept: the texture has its own hold on the memory.
  made->closeHandle();

  const PhImage image = patternImage(64, 48, 3);
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    // Asking to cycle must not send the pixels to a texture of the engine's
    // own: the maker would never see them.
    ASSERT_TRUE(
        texture->uploadFromImage(*commandBuffer, image, /*cycle=*/true));
    ASSERT_TRUE(commandBuffer->submit());
  }
  EXPECT_EQ(_native.read(*made), bytesOf(image));

  std::vector<uint8_t> downloaded(image.totalBytes());
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(texture->download(*commandBuffer, downloaded.data()));
  }
  EXPECT_EQ(downloaded, bytesOf(image));
}

TEST_F(PhGpuSharedTexture, WrongSizeIsRefusedNotOpened) {
  auto made = _native.createShared(64, 48);
  ASSERT_NE(made, nullptr);

  auto texture = _device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::Sampler |
                    PhGpuTextureUsage::ColorTarget);
  texture->setSize(128, 48);
  texture->setExternal(made->external);
  EXPECT_FALSE(texture->create());
  made->closeHandle();
}

#if defined(PH_TEST_VULKAN)
// Vulkan does not refuse the memory of another device: opening it is
// undefined. So it is refused before it gets that far, by what its maker says
// of it -- and not opened at all when the maker does not say.
TEST_F(PhGpuSharedTexture, MemoryOfAnotherDeviceIsRefusedNotOpened) {
  auto made = _native.createShared(64, 48);
  ASSERT_NE(made, nullptr);
  const auto refused = [&](const PhGpuExternalTexture &external) {
    auto texture = _device->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ColorTarget);
    texture->setSize(64, 48);
    texture->setExternal(external);
    return !texture->create();
  };

  PhGpuExternalTexture elsewhere = made->external;
  elsewhere.adapter.device[0] ^= 0xff;
  EXPECT_TRUE(refused(elsewhere));

  PhGpuExternalTexture unsaid = made->external;
  unsaid.adapter = {};
  EXPECT_TRUE(refused(unsaid));

  EXPECT_FALSE(refused(made->external)) << "it is this device's, after all";
}
#endif

#if defined(PH_TEST_METAL)
// Metal opens a surface as whatever it is told the texture is, and reads the
// memory accordingly: texels its rows have no room for would reach past
// their end. So that is refused before Metal is asked.
TEST_F(PhGpuSharedTexture, TexelsTheSurfaceHasNoRoomForAreRefusedNotOpened) {
  auto made = _native.createShared(64, 48);
  ASSERT_NE(made, nullptr);
  const auto opens = [&](PhGpuTextureFormat format) {
    auto texture = _device->newTexture();
    texture->setFormat(format);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ColorTarget);
    texture->setSize(64, 48);
    texture->setExternal(made->external);
    return texture->create();
  };
  EXPECT_FALSE(opens(PhGpuTextureFormat::RGBA16F));
  EXPECT_FALSE(opens(PhGpuTextureFormat::RGBA32F));
  // Four bytes a texel either way round: the surface is blue-first to
  // whoever made it, and red-first to those who open it so.
  EXPECT_TRUE(opens(PhGpuTextureFormat::RGBA8));
  EXPECT_TRUE(opens(PhGpuTextureFormat::BGRA8));
}

// A surface's rows are longer than its pixels need unless the width happens
// to fill them, and a view is whatever size its panel is.
TEST_F(PhGpuSharedTexture, ASurfaceWhoseRowsArePaddedIsReadRowByRow) {
  auto made = _native.createShared(65, 47);
  ASSERT_NE(made, nullptr);
  ASSERT_GT(CVPixelBufferGetBytesPerRow(made->buffer), 65u * 4u)
      << "this size was meant to leave padding";

  auto texture = _device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::Sampler |
                    PhGpuTextureUsage::ColorTarget);
  texture->setSize(65, 47);
  texture->setExternal(made->external);
  ASSERT_TRUE(texture->create());

  const PhImage image = patternImage(65, 47, 11);
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(texture->uploadFromImage(*commandBuffer, image));
    ASSERT_TRUE(commandBuffer->submit());
  }
  EXPECT_EQ(_native.read(*made), bytesOf(image));

  std::vector<uint8_t> downloaded(image.totalBytes());
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(texture->download(*commandBuffer, downloaded.data()));
  }
  EXPECT_EQ(downloaded, bytesOf(image));
}
#endif

TEST_F(PhGpuSharedTexture, CopyFromIsWholeOnceTheWriteHasFinished) {
  auto made = _native.createShared(64, 48);
  ASSERT_NE(made, nullptr);

  auto shared = _device->newTexture();
  shared->setFormat(PhGpuTextureFormat::RGBA8);
  shared->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  shared->setSize(64, 48);
  shared->setExternal(made->external);
  ASSERT_TRUE(shared->create());
  made->closeHandle();
  EXPECT_TRUE(shared->writeFinished()) << "nothing was written yet";

  auto source = _device->newTexture();
  source->setFormat(PhGpuTextureFormat::RGBA8);
  source->setUsage(PhGpuTextureUsage::Sampler);
  source->setSize(64, 48);
  ASSERT_TRUE(source->create());

  for (uint8_t seed : {uint8_t{5}, uint8_t{9}}) {
    const PhImage image = patternImage(64, 48, seed);
    {
      std::lock_guard gpuLock(PhGpuServer::renderMutex());
      auto commandBuffer = _device->acquireCommandBuffer();
      ASSERT_TRUE(source->uploadFromImage(*commandBuffer, image));
      ASSERT_TRUE(shared->copyFrom(*commandBuffer, *source));
      EXPECT_FALSE(commandBuffer->isValid()) << "copyFrom submits";
    }
    shared->waitForWrite();
    EXPECT_TRUE(shared->writeFinished());
    EXPECT_EQ(_native.read(*made), bytesOf(image));
  }

  // Another size is not a copy: the command buffer still goes out.
  auto otherSize = _device->newTexture();
  otherSize->setFormat(PhGpuTextureFormat::RGBA8);
  otherSize->setUsage(PhGpuTextureUsage::Sampler);
  otherSize->setSize(32, 32);
  ASSERT_TRUE(otherSize->create());
  std::lock_guard gpuLock(PhGpuServer::renderMutex());
  auto commandBuffer = _device->acquireCommandBuffer();
  EXPECT_FALSE(shared->copyFrom(*commandBuffer, *otherSize));
  EXPECT_FALSE(commandBuffer->isValid());
}

// The producer's half on its own, drawing the way a panel's texture preview
// is drawn: scaled to the size it is shown at, premultiplied for a compositor
// that blends what it is given.
TEST_F(PhGpuSharedTexture,
       WriterDrawsAPremultipliedPictureAndPublishesItWhole) {
  // Half-transparent orange, the same in every pixel, so scaling it changes
  // nothing and what premultiplying did can be read off any of them.
  PhImage image;
  image.resize(64, 48, PhImage::Format::RGBA8);
  for (size_t i = 0; i < image.totalBytes(); i += 4) {
    image.data()[i + 0] = 200;
    image.data()[i + 1] = 100;
    image.data()[i + 2] = 50;
    image.data()[i + 3] = 128;
  }
  auto source = _device->newTexture();
  source->setFormat(PhGpuTextureFormat::RGBA8);
  source->setUsage(PhGpuTextureUsage::Sampler);
  source->setSize(64, 48);
  ASSERT_TRUE(source->create());
  auto sampler = _device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  ASSERT_TRUE(sampler->create());

  // Shown smaller than it is.
  auto view = ViewTextures::create(_native, 32, 24);
  ASSERT_NE(view.swapchain, nullptr);
  PhGpuSharedSwapchainWriter writer;
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    ASSERT_TRUE(writer.bind(view.swapchain, *_device));
    EXPECT_TRUE(writer.isOpen());
    EXPECT_FALSE(writer.publish()) << "nothing was drawn yet";

    auto upload = _device->acquireCommandBuffer();
    ASSERT_TRUE(source->uploadFromImage(*upload, image));
    ASSERT_TRUE(upload->submit());

    PhGpuTexture *target = writer.begin();
    ASSERT_NE(target, nullptr);
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(
        PhPremultipliedBlit::draw(*commandBuffer, *source, *sampler, *target));
    ASSERT_TRUE(target->submitWrite(*commandBuffer));
    writer.commit(7);

    EXPECT_TRUE(writer.isPending());
    EXPECT_EQ(writer.begin(), nullptr) << "one picture at a time";
  }
  // Not the consumer's until it is published.
  EXPECT_EQ(view.swapchain->acquireForRead().index, -1);

  ASSERT_TRUE(writer.publish(/*wait=*/true));
  EXPECT_FALSE(writer.isPending());
  EXPECT_EQ(writer.publishedFrameIndex(), 7u);
  const auto shown = view.swapchain->acquireForRead();
  ASSERT_GE(shown.index, 0);
  EXPECT_EQ(shown.frameIndex, 7u);

  const auto pixels = _native.read(view.at(shown.index));
  ASSERT_EQ(pixels.size(), 32u * 24u * 4u);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    // 200, 100, 50 at alpha 128/255.
    ASSERT_NEAR(pixels[i + 0], 100, 2) << "pixel " << i / 4;
    ASSERT_NEAR(pixels[i + 1], 50, 2);
    ASSERT_NEAR(pixels[i + 2], 25, 2);
    ASSERT_NEAR(pixels[i + 3], 128, 1);
  }
}

// Bound to other textures while a picture is on its way into the old ones:
// that picture is nobody's any more, and the writer starts over.
TEST_F(PhGpuSharedTexture, WriterStartsOverWhenBoundToOtherTextures) {
  auto first = ViewTextures::create(_native, 64, 48);
  auto second = ViewTextures::create(_native, 96, 48);
  ASSERT_NE(first.swapchain, nullptr);
  ASSERT_NE(second.swapchain, nullptr);
  auto source = _device->newTexture();
  source->setFormat(PhGpuTextureFormat::RGBA8);
  source->setUsage(PhGpuTextureUsage::Sampler);
  source->setSize(64, 48);
  ASSERT_TRUE(source->create());

  PhGpuSharedSwapchainWriter writer;
  std::lock_guard gpuLock(PhGpuServer::renderMutex());
  ASSERT_TRUE(writer.bind(first.swapchain, *_device));
  PhGpuTexture *target = writer.begin();
  ASSERT_NE(target, nullptr);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(target->copyFrom(*commandBuffer, *source));
  writer.commit(1);

  ASSERT_TRUE(writer.bind(second.swapchain, *_device));
  EXPECT_FALSE(writer.isPending());
  EXPECT_FALSE(writer.publish(/*wait=*/true));
  EXPECT_EQ(first.swapchain->acquireForRead().index, -1)
      << "a picture for textures no longer drawn for was published";
  EXPECT_NE(writer.begin(), nullptr);
  writer.cancel();

  writer.release();
  EXPECT_FALSE(writer.isOpen());
  EXPECT_EQ(writer.begin(), nullptr);
}

// What one consumer's textures were refused, its next ones are too, without
// the device being asked again.
TEST_F(PhGpuSharedTexture, WriterRefusesTheNextTexturesOfAConsumerItRefused) {
  const auto unopenable = [this](uintptr_t base) {
    PhGpuSharedSwapchain::Desc desc;
    desc.width = 64;
    desc.height = 48;
    for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i)
      desc.textures.push_back(_native.unopenable(base + i));
    return std::make_shared<PhGpuSharedSwapchain>(std::move(desc));
  };
  auto first = unopenable(0xdead0);
  PhGpuSharedSwapchainWriter writer;
  std::lock_guard gpuLock(PhGpuServer::renderMutex());
  EXPECT_FALSE(writer.bind(first, *_device));
  EXPECT_TRUE(first->rejected());
  EXPECT_FALSE(writer.isOpen());
  EXPECT_EQ(writer.begin(), nullptr);

  // Openable, as it happens -- but from the consumer that was just refused.
  auto next = ViewTextures::create(_native, 64, 48);
  ASSERT_NE(next.swapchain, nullptr);
  EXPECT_FALSE(writer.bind(next.swapchain, *_device));
  EXPECT_TRUE(next.swapchain->rejected());
}

// The picture a view gets in its own textures is the one it would have been
// sent as pixels.
TEST_F(PhGpuSharedTexture, RuntimeDrawsAViewIntoItsSharedTextures) {
  std::string cameraId;
  auto scene = emptyScene(cameraId);
  PhSceneRuntime runtime(scene);

  auto request = viewRequest(cameraId, 96, 64);
  runtime.setRenderRequest(request);
  const auto readBack = nextFrame(runtime, nullptr);
  ASSERT_NE(readBack, nullptr);
  ASSERT_FALSE(readBack->rgba.empty());
  EXPECT_EQ(readBack->sharedTargets, nullptr);

  auto view = ViewTextures::create(_native, 96, 64);
  ASSERT_NE(view.swapchain, nullptr);
  request.sharedTargets = view.swapchain;
  runtime.setRenderRequest(request);
  const auto shared = nextFrame(runtime, readBack);
  ASSERT_NE(shared, nullptr);
  ASSERT_TRUE(shared->isValid());
  EXPECT_FALSE(view.swapchain->rejected());
  EXPECT_EQ(shared->sharedTargets, view.swapchain);
  EXPECT_TRUE(shared->rgba.empty()) << "nothing should have been read back";
  EXPECT_EQ(shared->width, 96);
  EXPECT_EQ(shared->height, 64);

  const auto shown = view.swapchain->acquireForRead();
  ASSERT_GE(shown.index, 0);
  EXPECT_EQ(shown.frameIndex, shared->frameIndex);
  EXPECT_EQ(_native.read(view.at(shown.index)), readBack->rgba);
}

// A change under the same request is drawn without waiting for the GPU, so
// its picture is published a step later -- and has to arrive with nothing
// else happening after it.
TEST_F(PhGpuSharedTexture, SharedViewShowsAChangeWithoutAnotherChange) {
  std::string cameraId;
  auto scene = emptyScene(cameraId);
  PhSceneRuntime runtime(scene);

  auto view = ViewTextures::create(_native, 96, 64);
  ASSERT_NE(view.swapchain, nullptr);
  auto request = viewRequest(cameraId, 96, 64);
  request.sharedTargets = view.swapchain;
  runtime.setRenderRequest(request);
  const auto first = nextFrame(runtime, nullptr);
  ASSERT_NE(first, nullptr);
  const auto shownFirst = view.swapchain->acquireForRead();
  ASSERT_GE(shownFirst.index, 0);
  const auto blue = _native.read(view.at(shownFirst.index));

  request.clearColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  runtime.setRenderRequest(request);
  const auto second = nextFrame(runtime, first);
  ASSERT_NE(second, nullptr) << "the change's picture never arrived";
  EXPECT_EQ(second->sharedTargets, view.swapchain);

  const auto shownSecond = view.swapchain->acquireForRead();
  EXPECT_TRUE(shownSecond.changed);
  EXPECT_NE(shownSecond.index, shownFirst.index)
      << "drawn over the texture that was on screen";
  const auto red = _native.read(view.at(shownSecond.index));
  ASSERT_GE(red.size(), 4u);
  EXPECT_GT(red[0], 200);
  EXPECT_LT(red[2], 15);
  // The one that was on screen is untouched: it may still be being shown.
  EXPECT_EQ(_native.read(view.at(shownFirst.index)), blue);
}

// A view that is being resized brings new textures while the picture for the
// old ones is still being drawn, many times a second while a splitter is
// dragged. The runtime has to come out of that still drawing.
//
// ⚠️ This walks the path; it does not catch the fault that path once had.
// Letting go of the old textures' fence before it had signalled took the GPU
// device down (see PhGpuTexture::destroy), but only when another thread's
// submission picked the fence up in between -- the editor with two scenes and
// an output open, not one runtime stepped by hand.
TEST_F(PhGpuSharedTexture, ReplacingTexturesMidPictureLeavesTheDeviceStanding) {
  std::string cameraId;
  auto scene = emptyScene(cameraId);
  PhSceneRuntime runtime(scene);

  // Large, so the GPU is still on a picture when the next textures arrive,
  // and made ahead of the step that needs them, so nothing but that step
  // stands between the two.
  const int height = 2160;
  auto request = viewRequest(cameraId, 3840, height);
  auto next = ViewTextures::create(_native, 3840, height);
  for (int i = 0; i < 12; ++i) {
    auto view = std::move(next);
    ASSERT_NE(view.swapchain, nullptr);
    request.width = static_cast<int>(view.swapchain->desc().width);
    request.sharedTargets = view.swapchain;
    runtime.setRenderRequest(request);
    runtime.update(); // a new size: drawn and published at once

    next = ViewTextures::create(_native, 3840 - (i % 3 + 1) * 64, height);

    // The same view, changed: drawn without waiting, so the picture is still
    // on its way when the next size arrives on the step after.
    request.clearColor = PhColor(i % 2 ? 1.0f : 0.0f, 0.0f, 1.0f, 1.0f);
    runtime.setRenderRequest(request);
    runtime.update();
  }

  // Still drawing, and still drawing what it is asked to.
  auto view = ViewTextures::create(_native, 96, 64);
  ASSERT_NE(view.swapchain, nullptr);
  request.width = 96;
  request.height = 64;
  request.clearColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  request.sharedTargets = view.swapchain;
  runtime.setRenderRequest(request);
  const auto last = runtime.latestFrame(1);
  const auto frame = nextFrame(runtime, last);
  ASSERT_NE(frame, nullptr);
  ASSERT_EQ(frame->sharedTargets, view.swapchain);
  const auto shown = view.swapchain->acquireForRead();
  ASSERT_GE(shown.index, 0);
  const auto red = _native.read(view.at(shown.index));
  ASSERT_GE(red.size(), 4u);
  EXPECT_GT(red[0], 200);
  EXPECT_LT(red[2], 15);
}

// Textures the engine's device cannot open -- another adapter's, say -- are
// said so, and the view gets its pictures as pixels after all.
TEST_F(PhGpuSharedTexture, TexturesThatCannotBeOpenedFallBackToPixels) {
  std::string cameraId;
  auto scene = emptyScene(cameraId);
  PhSceneRuntime runtime(scene);

  PhGpuSharedSwapchain::Desc desc;
  desc.width = 96;
  desc.height = 64;
  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i)
    desc.textures.push_back(_native.unopenable(0xdead0 + i));
  auto swapchain = std::make_shared<PhGpuSharedSwapchain>(std::move(desc));

  auto request = viewRequest(cameraId, 96, 64);
  request.sharedTargets = swapchain;
  runtime.setRenderRequest(request);
  const auto frame = nextFrame(runtime, nullptr);
  ASSERT_NE(frame, nullptr);
  EXPECT_TRUE(swapchain->rejected());
  EXPECT_EQ(frame->sharedTargets, nullptr);
  EXPECT_FALSE(frame->rgba.empty());
}

// Textures of another size than the request are not drawn into: the picture
// would be the wrong shape for them.
TEST_F(PhGpuSharedTexture, TexturesOfAnotherSizeAreNotUsed) {
  std::string cameraId;
  auto scene = emptyScene(cameraId);
  PhSceneRuntime runtime(scene);

  auto view = ViewTextures::create(_native, 96, 64);
  ASSERT_NE(view.swapchain, nullptr);
  auto request = viewRequest(cameraId, 80, 48);
  request.sharedTargets = view.swapchain;
  runtime.setRenderRequest(request);
  const auto frame = nextFrame(runtime, nullptr);
  ASSERT_NE(frame, nullptr);
  EXPECT_EQ(frame->sharedTargets, nullptr);
  EXPECT_EQ(frame->width, 80);
  EXPECT_FALSE(frame->rgba.empty());
  EXPECT_FALSE(view.swapchain->rejected()) << "they open fine; they do not fit";
}

#endif // PH_TEST_NATIVE_DEVICE

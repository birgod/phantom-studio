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
    desc.textures.push_back(
        {PhGpuExternalTexture::Kind::D3D12Handle, static_cast<uintptr_t>(i + 1)});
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
    EXPECT_NE(index, a) << "drawn while the frame that sampled it was in flight";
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
  EXPECT_EQ(chain.acquireForWrite(), index) << "a cancelled write is free again";
}

TEST(PhGpuSharedSwapchain, ReleaseRunsWhenTheLastReferenceGoes) {
  int released = 0;
  auto chain = std::make_shared<PhGpuSharedSwapchain>(descOf(4),
                                                      [&] { ++released; });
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
  bool init() {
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
    if (FAILED(_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&_queue))) ||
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

  // A texture both devices can use, resting in the COMMON state, and the
  // handle the engine opens it by.
  ComPtr<ID3D12Resource> createShared(uint32_t width, uint32_t height,
                                      HANDLE *handle) {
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
    ComPtr<ID3D12Resource> resource;
    if (FAILED(_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON,
            nullptr, IID_PPV_ARGS(&resource))))
      return nullptr;
    if (FAILED(_device->CreateSharedHandle(resource.Get(), nullptr, GENERIC_ALL,
                                           nullptr, handle)))
      return nullptr;
    return resource;
  }

  // RGBA8 pixels of `texture`, row after row.
  std::vector<uint8_t> read(ID3D12Resource *texture) {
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

// What a view brings to be drawn into: the textures, as the view's own device
// has them, and the swapchain that names them to the engine.
struct ViewTextures {
  std::vector<ComPtr<ID3D12Resource>> resources;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;

  static ViewTextures create(NativeDevice &native, uint32_t width,
                             uint32_t height) {
    ViewTextures view;
    PhGpuSharedSwapchain::Desc desc;
    desc.width = width;
    desc.height = height;
    std::vector<HANDLE> handles;
    for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
      HANDLE handle = nullptr;
      auto resource = native.createShared(width, height, &handle);
      if (!resource)
        return {};
      view.resources.push_back(std::move(resource));
      handles.push_back(handle);
      desc.textures.push_back({PhGpuExternalTexture::Kind::D3D12Handle,
                               reinterpret_cast<uintptr_t>(handle)});
    }
    view.swapchain = std::make_shared<PhGpuSharedSwapchain>(
        std::move(desc), [handles = std::move(handles)] {
          for (HANDLE handle : handles)
            CloseHandle(handle);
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
    if (!_device || _device->getDriverName() != "direct3d12")
      GTEST_SKIP() << "not on the Direct3D 12 driver";
    // After the engine's: a Direct3D 12 device is one per adapter, and this
    // is that same device seen from outside.
    if (!_native.init())
      GTEST_SKIP() << "no Direct3D 12 device of our own";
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
  HANDLE handle = nullptr;
  auto resource = _native.createShared(64, 48, &handle);
  ASSERT_NE(resource, nullptr);

  auto texture = _device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  texture->setSize(64, 48);
  texture->setExternal({PhGpuExternalTexture::Kind::D3D12Handle,
                        reinterpret_cast<uintptr_t>(handle)});
  ASSERT_TRUE(texture->create());
  EXPECT_TRUE(texture->isExternal());
  // Not kept: the texture has its own hold on the memory.
  CloseHandle(handle);

  const PhImage image = patternImage(64, 48, 3);
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    // Asking to cycle must not send the pixels to a texture of the engine's
    // own: the maker would never see them.
    ASSERT_TRUE(texture->uploadFromImage(*commandBuffer, image, /*cycle=*/true));
    ASSERT_TRUE(commandBuffer->submit());
  }
  EXPECT_EQ(_native.read(resource.Get()), bytesOf(image));

  std::vector<uint8_t> downloaded(image.totalBytes());
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(texture->download(*commandBuffer, downloaded.data()));
  }
  EXPECT_EQ(downloaded, bytesOf(image));
}

TEST_F(PhGpuSharedTexture, WrongSizeIsRefusedNotOpened) {
  HANDLE handle = nullptr;
  auto resource = _native.createShared(64, 48, &handle);
  ASSERT_NE(resource, nullptr);

  auto texture = _device->newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  texture->setSize(128, 48);
  texture->setExternal({PhGpuExternalTexture::Kind::D3D12Handle,
                        reinterpret_cast<uintptr_t>(handle)});
  EXPECT_FALSE(texture->create());
  CloseHandle(handle);
}

TEST_F(PhGpuSharedTexture, CopyFromIsWholeOnceTheWriteHasFinished) {
  HANDLE handle = nullptr;
  auto resource = _native.createShared(64, 48, &handle);
  ASSERT_NE(resource, nullptr);

  auto shared = _device->newTexture();
  shared->setFormat(PhGpuTextureFormat::RGBA8);
  shared->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  shared->setSize(64, 48);
  shared->setExternal({PhGpuExternalTexture::Kind::D3D12Handle,
                       reinterpret_cast<uintptr_t>(handle)});
  ASSERT_TRUE(shared->create());
  CloseHandle(handle);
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
    EXPECT_EQ(_native.read(resource.Get()), bytesOf(image));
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
TEST_F(PhGpuSharedTexture, WriterDrawsAPremultipliedPictureAndPublishesItWhole) {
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

  const auto pixels = _native.read(view.resources[shown.index].Get());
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
  const auto unopenable = [](uintptr_t base) {
    PhGpuSharedSwapchain::Desc desc;
    desc.width = 64;
    desc.height = 48;
    for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i)
      desc.textures.push_back(
          {PhGpuExternalTexture::Kind::D3D12Handle, base + i});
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
  EXPECT_EQ(_native.read(view.resources[shown.index].Get()), readBack->rgba);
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
  const auto blue = _native.read(view.resources[shownFirst.index].Get());

  request.clearColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  runtime.setRenderRequest(request);
  const auto second = nextFrame(runtime, first);
  ASSERT_NE(second, nullptr) << "the change's picture never arrived";
  EXPECT_EQ(second->sharedTargets, view.swapchain);

  const auto shownSecond = view.swapchain->acquireForRead();
  EXPECT_TRUE(shownSecond.changed);
  EXPECT_NE(shownSecond.index, shownFirst.index)
      << "drawn over the texture that was on screen";
  const auto red = _native.read(view.resources[shownSecond.index].Get());
  ASSERT_GE(red.size(), 4u);
  EXPECT_GT(red[0], 200);
  EXPECT_LT(red[2], 15);
  // The one that was on screen is untouched: it may still be being shown.
  EXPECT_EQ(_native.read(view.resources[shownFirst.index].Get()), blue);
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
  const auto red = _native.read(view.resources[shown.index].Get());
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
    desc.textures.push_back(
        {PhGpuExternalTexture::Kind::D3D12Handle, static_cast<uintptr_t>(0xdead0 + i)});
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

#endif // _WIN32

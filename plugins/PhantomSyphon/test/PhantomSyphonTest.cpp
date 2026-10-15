#include "PhSyphonOutputTarget.hpp"
#include "PhSyphonReceiver.hpp"
#include "PhSyphonServers.hpp"
#include "PhSyphonSurface.hpp"
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhLayerCompositor.hpp>
#import <Syphon/SyphonClientBase.h>
#import <Syphon/SyphonServerBase.h>
#import <Syphon/SyphonServerDirectory.h>
#import <Syphon/SyphonSubclassing.h>
#include <algorithm>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

// Both directions against Syphon's own server and client, the way another
// application would be on the other end: a server of ours read by a plain
// client, and a plain server read by a receiver of ours. Each runs on the real
// GPU, through the engine's view of the IOSurface, so a pass here means the
// pixels arrive -- not only that the calls returned true.
namespace {

using namespace std::chrono_literals;

constexpr int kWidth = 64;
constexpr int kHeight = 48;

class PhantomSyphonTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    // The plugin's sources are built into this test. Loading the plugin too
    // would put a second copy of every Syphon class in the process, and the
    // runtime would pick one of each for both.
    setenv("PH_SAFE_MODE", "1", 1);
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    if (!PhSyphonSurface::available())
      GTEST_SKIP() << PhSyphonSurface::unavailableReason();
    _device = PhEngine::getInstance().getSubsystem<PhGpuServer>()->getDevice();
  }
  PhGpuDevice *_device = nullptr;
};

bool PhantomSyphonTest::_engineReady = false;

// Servers are announced by distributed notification, which this process only
// hears while its main run loop runs -- the editor's event loop does that.
void pumpRunLoop() { CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.016, false); }

std::unique_ptr<PhGpuTexture> makeSource(PhGpuDevice &device, uint8_t r,
                                         uint8_t g, uint8_t b) {
  PhImage image;
  image.resize(kWidth, kHeight, PhImage::Format::RGBA8);
  auto *p = image.data();
  for (int i = 0; i < kWidth * kHeight; ++i) {
    p[i * 4 + 0] = r;
    p[i * 4 + 1] = g;
    p[i * 4 + 2] = b;
    p[i * 4 + 3] = 255;
  }
  auto texture = device.newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(kWidth, kHeight);
  texture->setUsage(PhGpuTextureUsage::Sampler);
  if (!texture->create())
    return nullptr;
  auto cb = device.acquireCommandBuffer();
  if (!cb || !texture->uploadFromImage(*cb, image))
    return nullptr;
  cb->submit(/*waitForIdle=*/true);
  return texture;
}

// The centre pixel of a surface, as stored (BGRA).
std::vector<uint8_t> centrePixel(IOSurfaceRef surface) {
  if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, nullptr) != kIOReturnSuccess)
    return {};
  const auto *base = static_cast<const uint8_t *>(IOSurfaceGetBaseAddress(surface));
  const auto *pixel = base +
                      (IOSurfaceGetHeight(surface) / 2) *
                          IOSurfaceGetBytesPerRow(surface) +
                      (IOSurfaceGetWidth(surface) / 2) * 4;
  std::vector<uint8_t> result(pixel, pixel + 4);
  IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, nullptr);
  return result;
}

NSDictionary *findServer(NSString *name) {
  for (NSDictionary *description in
       [[SyphonServerDirectory sharedDirectory] servers]) {
    if ([description[SyphonServerDescriptionNameKey] isEqual:name])
      return description;
  }
  return nil;
}

TEST_F(PhantomSyphonTest, OutputIsReceivedByAnotherSyphonClient) {
  auto source = makeSource(*_device, 255, 128, 0);
  ASSERT_TRUE(source);

  PhSyphonOutputTarget target("PhantomSyphonTest Out", kWidth, kHeight);
  ASSERT_TRUE(target.open());
  EXPECT_EQ(target.describe(), "Syphon \"PhantomSyphonTest Out\"");
  PhLayerCompositor compositor;
  PhCompositeLayer layer;
  layer.texture = source.get();

  // The other application: a plain client, reading the surface on the CPU.
  SyphonClientBase *client = nil;
  std::vector<uint8_t> pixel;
  size_t width = 0;
  size_t height = 0;
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    // Self-synchronized: it takes the render lock itself.
    target.present(compositor, {layer});
    pumpRunLoop();
    if (!client) {
      if (NSDictionary *description = findServer(@"PhantomSyphonTest Out"))
        client = [[SyphonClientBase alloc] initWithServerDescription:description
                                                             options:nil
                                                     newFrameHandler:nil];
      continue;
    }
    if (IOSurfaceRef surface = [client newSurface]) {
      width = IOSurfaceGetWidth(surface);
      height = IOSurfaceGetHeight(surface);
      pixel = centrePixel(surface);
      CFRelease(surface);
      if (pixel.size() == 4 && pixel[2] > 200)
        break;
    }
  }

  ASSERT_TRUE(client) << "the server was never announced";
  EXPECT_EQ(width, static_cast<size_t>(kWidth));
  EXPECT_EQ(height, static_cast<size_t>(kHeight));
  ASSERT_EQ(pixel.size(), 4u) << "nothing was received";
  // BGRA as stored.
  EXPECT_NEAR(pixel[0], 0, 2);
  EXPECT_NEAR(pixel[1], 128, 2);
  EXPECT_NEAR(pixel[2], 255, 2);
  EXPECT_EQ(pixel[3], 255);

  [client stop];
  target.close();
}

TEST_F(PhantomSyphonTest, ServerIsReceivedAsAnEngineTexture) {
  // The other application: a plain server, drawing solid blue-green on the
  // CPU into the surface it publishes.
  SyphonServerBase *server =
      [[SyphonServerBase alloc] initWithName:@"PhantomSyphonTest In"
                                     options:nil];
  ASSERT_TRUE(server);
  IOSurfaceRef surface = [server newSurfaceForWidth:kWidth
                                             height:kHeight
                                            options:nil];
  ASSERT_TRUE(surface);
  ASSERT_EQ(IOSurfaceLock(surface, 0, nullptr), kIOReturnSuccess);
  auto *base = static_cast<uint8_t *>(IOSurfaceGetBaseAddress(surface));
  for (int y = 0; y < kHeight; ++y) {
    auto *row = base + y * IOSurfaceGetBytesPerRow(surface);
    for (int x = 0; x < kWidth; ++x) {
      row[x * 4 + 0] = 200; // B
      row[x * 4 + 1] = 100; // G
      row[x * 4 + 2] = 0;   // R
      row[x * 4 + 3] = 255;
    }
  }
  IOSurfaceUnlock(surface, 0, nullptr);
  [server publish];

  PhSyphonReceiver receiver("PhantomSyphonTest In");
  PhSyphonReceiver::Frame frame;
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    pumpRunLoop();
    // New frames, so the receiver has something to count.
    [server publish];
    frame = receiver.latest();
    if (frame.texture)
      break;
  }
  ASSERT_TRUE(frame.texture) << "no frame from 'PhantomSyphonTest In'";
  EXPECT_TRUE(receiver.isConnected());
  EXPECT_NE(receiver.connectedName().find("PhantomSyphonTest In"),
            std::string::npos);
  EXPECT_EQ(frame.texture->width(), static_cast<uint32_t>(kWidth));
  EXPECT_EQ(frame.texture->height(), static_cast<uint32_t>(kHeight));
  EXPECT_EQ(frame.texture->format(), PhGpuTextureFormat::BGRA8);

  const auto listed = PhSyphonServers::available();
  EXPECT_NE(std::find_if(listed.begin(), listed.end(),
                         [](const PhSyphonServers::Server &s) {
                           return s.name == "PhantomSyphonTest In";
                         }),
            listed.end());

  // Read back through the engine: this is the engine's view of the memory the
  // server drew into.
  std::vector<uint8_t> pixels(kWidth * kHeight * 4);
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    auto cb = _device->acquireCommandBuffer();
    ASSERT_TRUE(cb);
    ASSERT_TRUE(frame.texture->download(*cb, pixels.data()));
  }
  const size_t centre = ((kHeight / 2) * kWidth + kWidth / 2) * 4;
  EXPECT_NEAR(pixels[centre + 0], 200, 2);
  EXPECT_NEAR(pixels[centre + 1], 100, 2);
  EXPECT_NEAR(pixels[centre + 2], 0, 2);
  EXPECT_EQ(pixels[centre + 3], 255);

  // The server going away leaves its last frame showing.
  [server stop];
  const auto gone = std::chrono::steady_clock::now() + 5s;
  while (receiver.isConnected() && std::chrono::steady_clock::now() < gone)
    pumpRunLoop();
  EXPECT_FALSE(receiver.isConnected());
  EXPECT_TRUE(receiver.latest().texture);

  CFRelease(surface);
}

TEST(PhantomSyphonServers, DisplayNameAndMatching) {
  const PhSyphonServers::Server both{"Main", "Resolume", "uuid"};
  EXPECT_EQ(both.displayName(), "Resolume - Main");
  EXPECT_TRUE(both.matches(""));
  EXPECT_TRUE(both.matches("Resolume - Main"));
  EXPECT_TRUE(both.matches("Main"));
  EXPECT_FALSE(both.matches("Resolume"));

  const PhSyphonServers::Server unnamed{"", "Simple Server", "uuid"};
  EXPECT_EQ(unnamed.displayName(), "Simple Server");
  EXPECT_TRUE(unnamed.matches("Simple Server"));
}

} // namespace

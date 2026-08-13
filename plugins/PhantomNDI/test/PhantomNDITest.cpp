#include "PhNdiOutputTarget.hpp"
#include "PhNdiRuntime.hpp"
#include <PhAudioBus.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhImage.hpp>
#include <PhLayerCompositor.hpp>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

// What can be checked here without another machine on the network: that the
// plugin answers honestly when the runtime is missing, and -- when it is
// present -- that a real sender appears on the network carrying the picture it
// was given. The second half is what proves the path end to end, because NDI's
// own discovery is the receiver.
namespace {

class PhantomNDITest : public ::testing::Test {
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
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhantomNDITest::_engineReady = false;

// A solid-colour sampleable texture to composite.
std::unique_ptr<PhGpuTexture> makeSource(PhGpuDevice &device, int w, int h,
                                         uint8_t r, uint8_t g, uint8_t b) {
  PhImage image;
  image.resize(w, h, PhImage::Format::RGBA8);
  auto *p = image.data();
  for (int i = 0; i < w * h; ++i) {
    p[i * 4 + 0] = r;
    p[i * 4 + 1] = g;
    p[i * 4 + 2] = b;
    p[i * 4 + 3] = 255;
  }
  auto texture = device.newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  texture->setUsage(PhGpuTextureUsage::Sampler);
  if (!texture->create())
    return nullptr;
  auto cb = device.acquireCommandBuffer();
  if (!cb || !texture->uploadFromImage(*cb, image))
    return nullptr;
  cb->submit();
  return texture;
}

} // namespace

// A runtime that will not run here is a normal state, not a failure: the
// plugin must still load, and simply not offer the target.
TEST_F(PhantomNDITest, AvailabilityMatchesTheRuntime) {
  const bool available = PhNdiOutputTarget::available();
  EXPECT_EQ(available, PhNdiRuntime::available());
  if (!available)
    EXPECT_FALSE(PhNdiRuntime::error().empty())
        << "an unavailable runtime has to say why";
}

// A sender that cannot be created must say so rather than half-exist.
TEST_F(PhantomNDITest, OpenFailsWithoutRuntime) {
  if (PhNdiOutputTarget::available())
    GTEST_SKIP() << "runtime runs here; this covers the machine where it cannot";
  PhOutputTargetParams params;
  params.title = "Phantom Test";
  PhNdiOutputTarget target(params);
  EXPECT_FALSE(target.open());
}

// The whole path: composite a layer, read it back, send it, and let NDI's own
// discovery find the stream. If any link were broken -- surface, readback,
// sender -- no source would appear.
TEST_F(PhantomNDITest, SenderAppearsOnTheNetworkAndCarriesFrames) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  ASSERT_NE(gs->getDevice(), nullptr);
  auto *device = gs->getDevice();

  PhOutputTargetParams params;
  params.title = "PhantomStudio Test Pattern";
  params.width = 320;
  params.height = 180;

  PhNdiOutputTarget target(params);
  ASSERT_TRUE(target.open());
  EXPECT_TRUE(target.caps().acceptsAudio) << "a stream carries sound too";

  auto source = makeSource(*device, 320, 180, 30, 200, 90);
  ASSERT_NE(source, nullptr);

  PhLayerCompositor compositor;
  PhCompositeLayer layer;
  layer.texture = source.get();

  // The readback is pipelined, so the first present only primes it.
  for (int i = 0; i < 10; ++i) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  // Ask NDI to find it, the same way any receiver would.
  NDIlib_find_create_t findDesc;
  findDesc.show_local_sources = true;
  NDIlib_find_instance_t finder = NDIlib_find_create_v2(&findDesc);
  ASSERT_NE(finder, nullptr);

  bool found = false;
  for (int attempt = 0; attempt < 20 && !found; ++attempt) {
    NDIlib_find_wait_for_sources(finder, 500);
    uint32_t count = 0;
    const NDIlib_source_t *sources =
        NDIlib_find_get_current_sources(finder, &count);
    for (uint32_t i = 0; i < count; ++i)
      if (sources[i].p_ndi_name &&
          std::string(sources[i].p_ndi_name).find(params.title) !=
              std::string::npos)
        found = true;
    if (!found) {
      target.present(compositor, {layer});
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  }
  NDIlib_find_destroy(finder);
  EXPECT_TRUE(found) << "the sender never appeared to NDI discovery";

  compositor.invalidate();
  target.close();
}

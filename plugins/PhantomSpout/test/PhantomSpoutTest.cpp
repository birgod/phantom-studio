#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhOutputCompositor.hpp>
#include "PhSpoutBridge.hpp"
#include "PhSpoutOutputTarget.hpp"
#include "PhSpoutReceiver.hpp"
#include "PhSpoutSenders.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

#include <SpoutDX.h>
#include <gtest/gtest.h>

// Both directions against SpoutDX itself, the way another application would be
// on the other end: a sender of ours read by a plain SpoutDX receiver, and a
// plain SpoutDX sender read by a receiver of ours. Each runs on the real GPU,
// through the bridge, so a pass here means the keyed-mutex handover works and
// the pixels arrive -- not only that the calls returned true.
namespace {

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

constexpr int kWidth = 64;
constexpr int kHeight = 48;

class PhantomSpoutTest : public ::testing::Test {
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
    if (!PhSpoutD3D11::available())
      GTEST_SKIP() << PhSpoutD3D11::unavailableReason();
    _device = PhEngine::getInstance().getSubsystem<PhGpuServer>()->getDevice();
  }
  PhGpuDevice *_device = nullptr;
};

bool PhantomSpoutTest::_engineReady = false;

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

// The centre pixel of a Direct3D 11 texture, as stored (BGRA for BGRA8).
std::vector<uint8_t> centrePixel(ID3D11Device *device,
                                 ID3D11Texture2D *texture) {
  D3D11_TEXTURE2D_DESC desc;
  texture->GetDesc(&desc);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = 0;
  desc.MiscFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ComPtr<ID3D11Texture2D> staging;
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging)))
    return {};
  ComPtr<ID3D11DeviceContext> context;
  device->GetImmediateContext(&context);
  context->CopyResource(staging.Get(), texture);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
    return {};
  const auto *row = static_cast<const uint8_t *>(mapped.pData) +
                    (desc.Height / 2) * mapped.RowPitch;
  const auto *pixel = row + (desc.Width / 2) * 4;
  std::vector<uint8_t> result(pixel, pixel + 4);
  context->Unmap(staging.Get(), 0);
  return result;
}

TEST_F(PhantomSpoutTest, OutputIsReceivedByAnotherSpoutReceiver) {
  auto source = makeSource(*_device, 255, 128, 0);
  ASSERT_TRUE(source);

  PhSpoutOutputTarget target("PhantomSpoutTest Out", kWidth, kHeight);
  ASSERT_TRUE(target.open());
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();

  // The other application: SpoutDX on a device of its own.
  auto device = PhSpoutD3D11::createDevice();
  ASSERT_TRUE(device);
  spoutDX receiver;
  receiver.OpenDirectX11(device.Get());

  std::vector<uint8_t> pixel;
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard gpuLock(PhGpuServer::renderMutex());
      target.present(compositor, {layer});
    }
    // Spout may have named it "<name>_1"; describe() says which.
    const std::string described = target.describe();
    const auto first = described.find('"');
    const std::string name =
        described.substr(first + 1, described.rfind('"') - first - 1);
    receiver.SetReceiverName(name.c_str());
    if (receiver.ReceiveTexture() && !receiver.IsUpdated() &&
        receiver.GetSenderTexture()) {
      pixel = centrePixel(device.Get(), receiver.GetSenderTexture());
      if (!pixel.empty() && pixel[2] > 200)
        break;
    }
    std::this_thread::sleep_for(16ms);
  }

  EXPECT_EQ(receiver.GetSenderWidth(), static_cast<unsigned>(kWidth));
  EXPECT_EQ(receiver.GetSenderHeight(), static_cast<unsigned>(kHeight));
  EXPECT_EQ(receiver.GetSenderFormat(), DXGI_FORMAT_B8G8R8A8_UNORM);
  ASSERT_EQ(pixel.size(), 4u) << "nothing was received";
  // BGRA as stored.
  EXPECT_NEAR(pixel[0], 0, 2);
  EXPECT_NEAR(pixel[1], 128, 2);
  EXPECT_NEAR(pixel[2], 255, 2);
  EXPECT_EQ(pixel[3], 255);

  receiver.ReleaseReceiver();
  receiver.CloseDirectX11();
  target.close();
}

TEST_F(PhantomSpoutTest, SenderIsReceivedAsAnEngineTexture) {
  // The other application: a SpoutDX sender drawing solid blue-green.
  auto device = PhSpoutD3D11::createDevice();
  ASSERT_TRUE(device);
  std::vector<uint8_t> bgra(kWidth * kHeight * 4);
  for (size_t i = 0; i < bgra.size(); i += 4) {
    bgra[i + 0] = 200; // B
    bgra[i + 1] = 100; // G
    bgra[i + 2] = 0;   // R
    bgra[i + 3] = 255;
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = kWidth;
  desc.Height = kHeight;
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA data{bgra.data(), kWidth * 4, 0};
  ComPtr<ID3D11Texture2D> picture;
  ASSERT_TRUE(SUCCEEDED(device->CreateTexture2D(&desc, &data, &picture)));

  spoutDX sender;
  sender.OpenDirectX11(device.Get());
  sender.SetSenderName("PhantomSpoutTest In");
  ASSERT_TRUE(sender.SendTexture(picture.Get()));
  const std::string name = sender.GetName();

  const auto listed = PhSpoutSenders::available();
  EXPECT_NE(std::find(listed.begin(), listed.end(), name), listed.end());

  PhSpoutReceiver receiver(name);
  PhSpoutReceiver::Frame frame;
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    // New frames, so the receiver has something to count.
    sender.SendTexture(picture.Get());
    frame = receiver.latest();
    if (frame.texture)
      break;
    std::this_thread::sleep_for(16ms);
  }
  ASSERT_TRUE(frame.texture) << "no frame from '" << name << "'";
  EXPECT_TRUE(receiver.isConnected());
  EXPECT_EQ(receiver.connectedName(), name);
  EXPECT_EQ(frame.texture->width(), static_cast<uint32_t>(kWidth));
  EXPECT_EQ(frame.texture->height(), static_cast<uint32_t>(kHeight));
  EXPECT_EQ(frame.texture->format(), PhGpuTextureFormat::BGRA8);

  // Read back through the engine: this is the engine's view of the memory the
  // receiver's Direct3D 11 copy wrote.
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

  sender.ReleaseSender();
  sender.CloseDirectX11();
}

} // namespace

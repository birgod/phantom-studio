#include "PhEncodedOutputTarget.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <output/PhOutputSender.hpp>

#include <algorithm>
#include <chrono>
#include <vector>

namespace {
constexpr int kMaxAudioFramesPerSend = 4096;
} // namespace

struct PhEncodedOutputTarget::Impl {
  std::atomic<double> frameRate{30.0};
  std::unique_ptr<PhCanvasEncoder> encoder; // sender thread only
  std::chrono::steady_clock::time_point start;
  bool open = false;

  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  PhOutputSender thread;
  PhAudioTap *tap = nullptr;
  std::vector<float> audio;

  double clock() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  }

  bool ensureSurface(PhGpuDevice &device, int w, int h) {
    if (surface && width == w && height == h)
      return true;
    auto texture = device.newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    texture->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    width = w;
    height = h;
    return true;
  }
};

PhEncodedOutputTarget::PhEncodedOutputTarget(PhCanvasEncoder::Settings settings)
    : _impl(std::make_unique<Impl>()), _settings(settings) {
  _settings.width = std::max(2, _settings.width & ~1);
  _settings.height = std::max(2, _settings.height & ~1);
}

PhEncodedOutputTarget::~PhEncodedOutputTarget() {
  // close() must have run in the subclass, whose sink the encoder writes to.
  _impl->thread.stop();
}

PhOutputTargetCaps PhEncodedOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true;
  caps.requiresMainThread = false;
  return caps;
}

bool PhEncodedOutputTarget::open() {
  if (_impl->open)
    return true;
  std::string error;
  if (!openSink(error)) {
    PH_LOG_ERROR("PhantomStreaming: {}", error);
    return false;
  }
  _impl->start = std::chrono::steady_clock::now();
  _impl->open = true;
  Impl *impl = _impl.get();
  _impl->thread.start(
      "PhStreamingSend",
      [this, impl](const uint8_t *pixels, int w, int h) {
        if (!pixels || w != _settings.width || h != _settings.height)
          return;
        if (!impl->encoder) {
          PhCanvasEncoder::Settings s = _settings;
          s.frameRate = impl->frameRate.load();
          impl->encoder = std::make_unique<PhCanvasEncoder>(s, sink());
        }
        if (_keyframe.exchange(false))
          impl->encoder->requestKeyframe();
        impl->encoder->sendVideo(pixels, w * 4, impl->clock());
      },
      [impl] {
        if (!impl->tap || !impl->encoder)
          return;
        const int channels = impl->tap->channels();
        if (channels <= 0)
          return;
        const int frames = std::min(impl->tap->available(), kMaxAudioFramesPerSend);
        if (frames <= 0)
          return;
        impl->audio.resize(static_cast<size_t>(frames) * channels);
        const int got = impl->tap->read(impl->audio.data(), frames);
        if (got > 0)
          impl->encoder->sendAudio(impl->audio.data(), got, channels,
                                   impl->tap->sampleRate());
      });
  return true;
}

void PhEncodedOutputTarget::close() {
  if (!_impl->open)
    return;
  _impl->open = false;
  _impl->thread.stop();
  if (_impl->encoder)
    _impl->encoder->finish();
  _impl->encoder.reset();
  closeSink();
  _impl->surface.reset();
  _impl->tap = nullptr;
}

void PhEncodedOutputTarget::setFrameRate(PhFrameRatio ratio) {
  if (ratio.numerator > 0 && ratio.denominator > 0)
    _impl->frameRate = double(ratio.numerator) / ratio.denominator;
}

void PhEncodedOutputTarget::setAudioTap(PhAudioTap *tap) {
  _impl->thread.withSenderParked([this, tap] { _impl->tap = tap; });
}

void PhEncodedOutputTarget::present(PhOutputCompositor &compositor,
                                    const std::vector<PhOutputFeed> &layers) {
  if (!_impl->open)
    return;
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();
  const int w = _settings.width;
  const int h = _settings.height;
  if (!_impl->ensureSurface(*device, w, h))
    return;
  _impl->thread.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  if (!wanted() || !_impl->surface->canDownloadBorrowed())
    return;
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers))
    return;
  const auto frame = _impl->surface->downloadBorrowed(*cb);
  if (frame.isValid())
    _impl->thread.submit(frame.pixels, w, h, frame.slot);
}

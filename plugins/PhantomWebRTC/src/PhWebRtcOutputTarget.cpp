#include "PhWebRtcOutputTarget.hpp"

#include "PhWebRtcServer.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <output/PhOutputSender.hpp>

#include <algorithm>
#include <vector>

namespace {
// The tap fills at the mixer's pace; whatever has gathered is taken on each
// wake-up, up to this much.
constexpr int kMaxAudioFramesPerSend = 4096;
} // namespace

struct PhWebRtcOutputTarget::Impl {
  std::string streamName;
  uint16_t port = 0;
  PhWebRtcBroadcast::Settings settings;
  std::shared_ptr<PhWebRtcServer> server;
  std::shared_ptr<PhWebRtcBroadcast> broadcast;

  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  PhOutputSender thread;
  PhAudioTap *tap = nullptr; // read on the sender thread
  std::vector<float> audio;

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

  void sendAudio() {
    if (!tap || !broadcast)
      return;
    const int channels = tap->channels();
    if (channels <= 0)
      return;
    const int frames = std::min(tap->available(), kMaxAudioFramesPerSend);
    if (frames <= 0)
      return;
    audio.resize(static_cast<size_t>(frames) * channels);
    const int got = tap->read(audio.data(), frames);
    if (got > 0)
      broadcast->sendAudio(audio.data(), got, channels, tap->sampleRate());
  }
};

PhWebRtcOutputTarget::PhWebRtcOutputTarget(std::string streamName, uint16_t port,
                                           PhWebRtcBroadcast::Settings settings)
    : _impl(std::make_unique<Impl>()) {
  _impl->streamName = streamName.empty() ? "phantom" : std::move(streamName);
  _impl->port = port;
  // H.264 takes even sizes only.
  settings.width = std::max(2, settings.width & ~1);
  settings.height = std::max(2, settings.height & ~1);
  _impl->settings = std::move(settings);
}

PhWebRtcOutputTarget::~PhWebRtcOutputTarget() { close(); }

PhOutputTargetCaps PhWebRtcOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true;
  // No window: composited on the output worker like any stream.
  caps.requiresMainThread = false;
  return caps;
}

bool PhWebRtcOutputTarget::open() {
  std::string error;
  _impl->server = PhWebRtcServer::acquire(_impl->port, &error);
  if (!_impl->server) {
    PH_LOG_ERROR("PhantomWebRTC: cannot serve '{}': {}", _impl->streamName, error);
    return false;
  }
  _impl->broadcast = std::make_shared<PhWebRtcBroadcast>(_impl->settings);
  _impl->server->publish(PhWebRtcServer::Kind::Whep, _impl->streamName,
                         _impl->broadcast);
  auto *impl = _impl.get();
  _impl->thread.start(
      "PhWebRtcSend",
      [impl](const uint8_t *pixels, int w, int h) {
        if (impl->broadcast && pixels && w == impl->settings.width &&
            h == impl->settings.height)
          impl->broadcast->sendVideo(pixels, w * 4);
      },
      [impl] { impl->sendAudio(); });
  PH_LOG_INFO("PhantomWebRTC: watch '{}' at http://localhost:{}{}",
              _impl->streamName, _impl->server->port(),
              PhWebRtcServer::path(PhWebRtcServer::Kind::Whep, _impl->streamName));
  return true;
}

void PhWebRtcOutputTarget::close() {
  if (!_impl)
    return;
  // The sender thread is inside the broadcast; it stops first.
  _impl->thread.stop();
  if (_impl->server && _impl->broadcast)
    _impl->server->unpublish(PhWebRtcServer::Kind::Whep, _impl->streamName,
                             _impl->broadcast.get());
  if (_impl->broadcast)
    _impl->broadcast->close();
  _impl->broadcast.reset();
  _impl->server.reset();
  _impl->surface.reset();
  _impl->tap = nullptr;
}

void PhWebRtcOutputTarget::setFrameRate(PhFrameRatio ratio) {
  if (ratio.numerator <= 0 || ratio.denominator <= 0)
    return;
  // Read when the encoder opens, which is when the first viewer arrives.
  _impl->settings.frameRate = double(ratio.numerator) / ratio.denominator;
  if (_impl->broadcast)
    _impl->broadcast->setFrameRate(_impl->settings.frameRate);
}

void PhWebRtcOutputTarget::setAudioTap(PhAudioTap *tap) {
  _impl->thread.withSenderParked([this, tap] { _impl->tap = tap; });
}

void PhWebRtcOutputTarget::present(PhOutputCompositor &compositor,
                                   const std::vector<PhOutputFeed> &layers) {
  if (!_impl->broadcast)
    return;
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();
  const int w = _impl->settings.width;
  const int h = _impl->settings.height;
  if (!_impl->ensureSurface(*device, w, h))
    return;
  _impl->thread.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  // Nobody watching: nothing is composited or read back at all.
  if (_impl->broadcast->viewerCount() == 0)
    return;
  if (!_impl->surface->canDownloadBorrowed())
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

std::string PhWebRtcOutputTarget::describe() const {
  std::string desc = "WebRTC \"" + _impl->streamName + "\"";
  if (_impl->server && _impl->broadcast) {
    desc += " — http://localhost:" + std::to_string(_impl->server->port()) +
            PhWebRtcServer::path(PhWebRtcServer::Kind::Whep, _impl->streamName);
    const int viewers = _impl->broadcast->viewerCount();
    desc += viewers > 0 ? " — " + std::to_string(viewers) + " watching"
                        : " — nobody watching";
  }
  return desc;
}

#include "PhDeckLinkOutputTarget.hpp"
#include "PhDeckLinkApi.hpp"
#include <PhAudioBus.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLog.hpp>
#include <PhOutputSender.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr int kMaxAudioFramesPerWrite = 4096;

// The card decides which formats exist, so the mode is chosen from what it
// offers rather than assumed. Among the modes of the requested size, the
// highest frame rate wins -- a video wall fed at 30 when the card can do 60 is
// a downgrade nobody asked for.
BMDDisplayMode chooseMode(IDeckLinkOutput &output, int width, int height,
                          std::string *outName) {
  IDeckLinkDisplayModeIterator *iterator = nullptr;
  if (output.GetDisplayModeIterator(&iterator) != S_OK || !iterator)
    return bmdModeUnknown;

  BMDDisplayMode best = bmdModeUnknown;
  double bestRate = 0.0;
  IDeckLinkDisplayMode *mode = nullptr;
  while (iterator->Next(&mode) == S_OK) {
    if (mode->GetWidth() == width && mode->GetHeight() == height) {
      BMDTimeValue duration = 0;
      BMDTimeScale scale = 0;
      double rate = 0.0;
      if (mode->GetFrameRate(&duration, &scale) == S_OK && duration > 0)
        rate = static_cast<double>(scale) / static_cast<double>(duration);
      if (rate > bestRate) {
        bestRate = rate;
        best = mode->GetDisplayMode();
        if (outName) {
          const char *name = nullptr;
          if (mode->GetName(&name) == S_OK && name) {
            *outName = name;
            free(const_cast<char *>(name));
          }
        }
      }
    }
    phDeckLinkRelease(mode);
  }
  phDeckLinkRelease(iterator);
  return best;
}

} // namespace

struct PhDeckLinkOutputTarget::Impl {
  PhOutputTargetParams params;
  std::string deviceName;   // requested, empty = first available
  std::string resolvedName; // what was actually opened
  std::string modeName;

  IDeckLinkOutput *output = nullptr;
  IDeckLinkMutableVideoFrame *frame = nullptr;
  // Since SDK 15 a frame's memory is reached through this rather than from the
  // frame itself, bracketed by StartAccess/EndAccess -- the card may have the
  // buffer mapped, so writing to it is a period, not a pointer.
  IDeckLinkVideoBuffer *buffer = nullptr;
  bool audioEnabled = false;

  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  // Displaying happens here, not on the caller's thread: DisplayVideoFrameSync
  // blocks on the card's own clock (measured: 3-7 ms per frame), and on the
  // main thread that was the editor's UI waiting for a capture card.
  PhOutputSender thread;

  // Read on the sender thread, replaced on the main thread while it is parked.
  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<int32_t> samples;

  bool ensureSurface(PhGpuDevice &device, int w, int h) {
    if (surface && width == w && height == h)
      return true;
    auto texture = device.newTexture();
    // BGRA8, because that is what the card takes: the compositor writes the
    // card's pixel format directly and nothing converts anything afterwards.
    texture->setFormat(PhGpuTextureFormat::BGRA8);
    texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    width = w;
    height = h;
    return true;
  }

  void displayFrame(const uint8_t *pixels, size_t bytes) {
    if (!output || !frame || !pixels)
      return;
    if (buffer && buffer->StartAccess(bmdBufferAccessWrite) == S_OK) {
      void *destination = nullptr;
      if (buffer->GetBytes(&destination) == S_OK && destination)
        std::copy(pixels, pixels + bytes, static_cast<uint8_t *>(destination));
      buffer->EndAccess(bmdBufferAccessWrite);
    }
    output->DisplayVideoFrameSync(frame);
  }

  void writeAudio() {
    if (!tap || !output || !audioEnabled)
      return;
    const int channels = tap->channels();
    if (channels <= 0)
      return;
    const int frames = std::min(tap->available(), kMaxAudioFramesPerWrite);
    if (frames <= 0)
      return;

    interleaved.resize(static_cast<size_t>(frames) * channels);
    const int got = tap->read(interleaved.data(), frames);
    if (got <= 0)
      return;

    // The card takes integer samples; the mixer works in float.
    samples.resize(static_cast<size_t>(got) * channels);
    for (size_t i = 0; i < samples.size(); ++i) {
      const float clamped = std::clamp(interleaved[i], -1.0f, 1.0f);
      samples[i] = static_cast<int32_t>(clamped * 2147483647.0f);
    }

    uint32_t written = 0;
    output->WriteAudioSamplesSync(samples.data(), static_cast<uint32_t>(got),
                                  &written);
  }
};

PhDeckLinkOutputTarget::PhDeckLinkOutputTarget(
    const PhOutputTargetParams &params)
    : _impl(std::make_unique<Impl>()) {
  _impl->params = params;
  _impl->deviceName = params.deviceId;
}

PhDeckLinkOutputTarget::~PhDeckLinkOutputTarget() { close(); }

PhOutputTargetCaps PhDeckLinkOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true; // SDI embeds audio in the same signal
  // providesClock stays false while this drives the card synchronously. The
  // card does have its own clock, and using it means scheduled playback with a
  // completion callback asking for the next frame -- a different presentation
  // shape, not a flag.
  return caps;
}

bool PhDeckLinkOutputTarget::open() {
  _impl->output = phDeckLinkOpenOutput(_impl->deviceName, &_impl->resolvedName);
  if (!_impl->output) {
    PH_LOG_ERROR("PhantomDeckLink: no output device{}",
                 _impl->deviceName.empty()
                     ? std::string()
                     : " named '" + _impl->deviceName + "'");
    return false;
  }

  const int w = _impl->params.width > 0 ? _impl->params.width : 1920;
  const int h = _impl->params.height > 0 ? _impl->params.height : 1080;
  const BMDDisplayMode mode =
      chooseMode(*_impl->output, w, h, &_impl->modeName);
  if (mode == bmdModeUnknown) {
    PH_LOG_ERROR("PhantomDeckLink: '{}' has no {}x{} mode", _impl->resolvedName,
                 w, h);
    phDeckLinkRelease(_impl->output);
    return false;
  }

  if (_impl->output->EnableVideoOutput(mode, bmdVideoOutputFlagDefault) !=
      S_OK) {
    PH_LOG_ERROR("PhantomDeckLink: could not enable video output on '{}'",
                 _impl->resolvedName);
    phDeckLinkRelease(_impl->output);
    return false;
  }

  // One frame, reused: it is the card's buffer, and asking for a new one every
  // frame would allocate on the present path.
  if (_impl->output->CreateVideoFrame(w, h, w * 4, bmdFormat8BitBGRA,
                                      bmdFrameFlagDefault,
                                      &_impl->frame) != S_OK) {
    PH_LOG_ERROR("PhantomDeckLink: could not create a video frame");
    _impl->output->DisableVideoOutput();
    phDeckLinkRelease(_impl->output);
    return false;
  }

  if (_impl->frame->QueryInterface(IID_IDeckLinkVideoBuffer,
                                   reinterpret_cast<void **>(&_impl->buffer)) !=
      S_OK) {
    PH_LOG_ERROR("PhantomDeckLink: video frame exposes no writable buffer");
    phDeckLinkRelease(_impl->frame);
    _impl->output->DisableVideoOutput();
    phDeckLinkRelease(_impl->output);
    return false;
  }

  // Audio is optional: a card that cannot take it still sends pictures. The
  // channel count is the mixer's, since that is what the tap will deliver.
  uint32_t channels = 2;
  if (auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>())
    channels = static_cast<uint32_t>(std::max(2, audio->channels()));
  if (_impl->output->EnableAudioOutput(bmdAudioSampleRate48kHz,
                                       bmdAudioSampleType32bitInteger, channels,
                                       bmdAudioOutputStreamContinuous) == S_OK)
    _impl->audioEnabled = true;

  auto *impl = _impl.get();
  const size_t bytes = static_cast<size_t>(w) * h * 4;
  _impl->thread.start(
      "PhDeckLinkOut",
      [impl, bytes](const uint8_t *pixels, int, int) {
        impl->displayFrame(pixels, bytes);
      },
      [impl] { impl->writeAudio(); });

  PH_LOG_INFO("PhantomDeckLink: sending on '{}' ({})", _impl->resolvedName,
              _impl->modeName.empty() ? "unknown mode" : _impl->modeName);
  return true;
}

void PhDeckLinkOutputTarget::close() {
  if (!_impl)
    return;
  // Joins first: the thread is inside the card's frame and buffer.
  _impl->thread.stop();
  if (_impl->output) {
    if (_impl->audioEnabled)
      _impl->output->DisableAudioOutput();
    _impl->output->DisableVideoOutput();
  }
  phDeckLinkRelease(_impl->buffer);
  phDeckLinkRelease(_impl->frame);
  phDeckLinkRelease(_impl->output);
  _impl->audioEnabled = false;
  _impl->surface.reset();
  _impl->tap = nullptr;
}

void PhDeckLinkOutputTarget::setAudioTap(PhAudioTap *tap) {
  // The tap is read on the sender thread and destroyed by the caller right
  // after this returns null, so the swap waits for a write in progress.
  _impl->thread.withSenderParked([this, tap] { _impl->tap = tap; });
}

void PhDeckLinkOutputTarget::present(
    PhLayerCompositor &compositor,
    const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->output || !_impl->frame)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  const int w = _impl->params.width > 0 ? _impl->params.width : 1920;
  const int h = _impl->params.height > 0 ? _impl->params.height : 1080;
  if (!_impl->ensureSurface(*gs->getDevice(), w, h))
    return;

  // Null means the sender still holds every buffer, i.e. the card is behind the
  // scene. Skipping this frame is the answer -- waiting for it would put the
  // block back on this thread, which is what the thread exists to avoid.
  uint8_t *destination =
      _impl->thread.acquireReadbackBuffer(static_cast<size_t>(w) * h * 4);
  if (!destination)
    return;

  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers))
    return;

  // Pipelined: this hands back the previous frame and issues this one without
  // waiting. One frame of latency, no GPU stall on the present path.
  if (_impl->surface->download(*cb, destination, /*pipelined=*/true))
    _impl->thread.publishReadback(w, h);
}

std::string PhDeckLinkOutputTarget::describe() const {
  if (_impl->resolvedName.empty())
    return "DeckLink";
  std::string desc = "DeckLink \"" + _impl->resolvedName + "\"";
  if (!_impl->modeName.empty())
    desc += " — " + _impl->modeName;
  return desc;
}

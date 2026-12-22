#include "output/PhReadbackOutputTarget.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "output/PhOutputSender.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <vector>

namespace {

// The tap fills at the mixer's pace; whatever has gathered is taken on each
// wake-up, up to this much, so the two clocks never have to agree.
constexpr int kMaxAudioFramesPerSend = 4096;

uint64_t pack(PhFrameRatio ratio) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(ratio.numerator)) << 32) |
         static_cast<uint32_t>(ratio.denominator);
}

} // namespace

struct PhReadbackOutputTarget::Impl {
  std::string threadName;
  std::atomic<bool> open{false};
  std::chrono::steady_clock::time_point start;
  // Numerator high, denominator low: one word, so no reader sees one rate's
  // numerator beside another's denominator.
  std::atomic<uint64_t> frameRate{0};
  // Frames given up on with every slot held; the sender counts the ones it
  // replaced, over its whole life, so what it had counted at open is kept.
  std::atomic<uint64_t> refused{0};
  std::atomic<uint64_t> replacedBefore{0};

  std::unique_ptr<PhGpuTexture> surface;
  int surfaceWidth = 0;
  int surfaceHeight = 0;
  // What frames are composited for: SDR, or the HDR signal the subclass
  // carries. Fixed from open to close.
  PhColorSpace signal;

  PhOutputSender thread;
  // Read on the sender thread, replaced on the main thread while it is parked.
  PhAudioTap *tap = nullptr;
  std::vector<float> audio;

  bool ensureSurface(PhGpuDevice &device, int w, int h) {
    if (surface && surfaceWidth == w && surfaceHeight == h)
      return true;
    auto texture = device.newTexture();
    // Eight bits band PQ and HLG visibly.
    texture->setFormat(signal.isHdr() ? PhGpuTextureFormat::RGB10A2
                                      : PhGpuTextureFormat::RGBA8);
    texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    surfaceWidth = w;
    surfaceHeight = h;
    return true;
  }
};

PhReadbackOutputTarget::PhReadbackOutputTarget(std::string threadName,
                                               int width, int height,
                                               PhFrameRatio frameRate)
    : _impl(std::make_unique<Impl>()), _width(std::max(1, width)),
      _height(std::max(1, height)) {
  _impl->threadName = std::move(threadName);
  _impl->frameRate = pack(frameRate);
}

PhReadbackOutputTarget::~PhReadbackOutputTarget() {
  // The subclass has closed already (it owns what the callbacks reach); this
  // only makes sure no thread outlives the object.
  _impl->thread.stop();
}

PhOutputTargetCaps PhReadbackOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true;
  // No window to present on the application thread; on the output worker the
  // server composites under the GPU render lock, which the canvas reads need.
  caps.requiresMainThread = false;
  return caps;
}

bool PhReadbackOutputTarget::open() {
  if (_impl->open)
    return true;
  if (!openOutput())
    return false;
  _impl->signal = {};
  if (outputColor() != PhOutputColor::Sdr) {
    if (carriesHdr())
      _impl->signal = phOutputColorSpace(outputColor());
    else
      PH_LOG_WARN("{} sends SDR: an HDR signal is for outputs that carry one "
                  "(an HDR window, AJA, DeckLink, LL-HLS)",
                  describe());
  }
  setSignalColor(_impl->signal);
  // The surface follows the signal; one from an earlier open may not.
  _impl->surface.reset();
  _impl->start = std::chrono::steady_clock::now();
  _impl->refused = 0;
  _impl->replacedBefore = _impl->thread.droppedFrames();
  _impl->open = true;
  Impl *impl = _impl.get();
  _impl->thread.start(
      _impl->threadName,
      [this](const uint8_t *pixels, int w, int h) {
        if (pixels && w == _width && h == _height)
          sendVideo(pixels, w, h);
      },
      [this, impl] {
        PhAudioTap *tap = impl->tap;
        if (!tap)
          return;
        const int channels = tap->channels();
        if (channels <= 0)
          return;
        const int frames = std::min(tap->available(), kMaxAudioFramesPerSend);
        if (frames <= 0)
          return;
        impl->audio.resize(static_cast<size_t>(frames) * channels);
        const int got = tap->read(impl->audio.data(), frames);
        if (got > 0)
          sendAudio(impl->audio.data(), got, channels, tap->sampleRate());
      });
  return true;
}

void PhReadbackOutputTarget::close() {
  if (!_impl->open)
    return;
  _impl->open = false;
  // Joins first: the thread is inside the subclass's sender.
  _impl->thread.stop();
  closeOutput();
  _impl->surface.reset();
  _impl->tap = nullptr;
}

bool PhReadbackOutputTarget::isOpen() const { return _impl->open; }

void PhReadbackOutputTarget::sendAudio(const float *, int, int, int) {}

void PhReadbackOutputTarget::setFrameRate(PhFrameRatio ratio) {
  if (ratio.numerator > 0 && ratio.denominator > 0)
    _impl->frameRate = pack(ratio);
}

PhFrameRatio PhReadbackOutputTarget::frameRate() const {
  const uint64_t packed = _impl->frameRate.load(std::memory_order_relaxed);
  return {static_cast<int>(packed >> 32),
          static_cast<int>(packed & 0xffffffffu)};
}

double PhReadbackOutputTarget::secondsSinceOpen() const {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                       _impl->start)
      .count();
}

uint64_t PhReadbackOutputTarget::droppedFrames() const {
  return _impl->refused + _impl->thread.droppedFrames() - _impl->replacedBefore;
}

void PhReadbackOutputTarget::setAudioTap(PhAudioTap *tap) {
  // The caller destroys the old tap right after this returns, so the swap
  // waits for a send in progress.
  _impl->thread.withSenderParked([this, tap] { _impl->tap = tap; });
}

void PhReadbackOutputTarget::present(PhOutputCompositor &compositor,
                                     const std::vector<PhOutputFeed> &layers) {
  if (!_impl->open)
    return;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return;
  auto *device = gs->device();
  if (!_impl->ensureSurface(*device, _width, _height))
    return;
  // Give back what the sender has finished reading before asking for more:
  // the mapping is undone here because it was made here.
  _impl->thread.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  // Nobody to take it, or every slot still held (the sender is behind): the
  // frame is skipped before anything is paid for it.
  if (!wanted())
    return;
  if (!_impl->surface->canDownloadBorrowed()) {
    ++_impl->refused;
    return;
  }
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers,
                         PhColor(0.0f, 0.0f, 0.0f, 1.0f), _impl->signal))
    return;
  // Invalid while the pipelined readback primes.
  const auto frame = _impl->surface->downloadBorrowed(*cb);
  if (frame.isValid())
    _impl->thread.submit(frame.pixels, _width, _height, frame.slot);
}

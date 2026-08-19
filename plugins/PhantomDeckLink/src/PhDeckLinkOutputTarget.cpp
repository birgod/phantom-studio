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
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace {

constexpr int kMaxAudioFramesPerWrite = 4096;

// Frames in the card's queue. Three is the usual depth for scheduled playback:
// one on the wire, one ready behind it, one being refilled. Fewer and a late
// refill shows as a dropped frame; more only adds latency.
constexpr int kFrameQueueDepth = 3;

// The card decides which formats exist, so the mode is chosen from what it
// offers rather than assumed. Among the modes of the requested size, the
// highest frame rate wins -- a video wall fed at 30 when the card can do 60 is
// a downgrade nobody asked for.
BMDDisplayMode chooseMode(IDeckLinkOutput &output, int width, int height,
                          std::string *outName, BMDTimeValue *outDuration,
                          BMDTimeScale *outScale) {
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
        // Scheduled playback is expressed in the mode's own timing, so it is
        // taken here rather than derived from the rate afterwards: 59.94 is
        // 60000/1001, which no floating-point rate says exactly.
        if (outDuration)
          *outDuration = duration;
        if (outScale)
          *outScale = scale;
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
  int signalWidth = 0;
  int signalHeight = 0;
  std::string deviceName;   // requested, empty = first available
  std::string resolvedName; // what was actually opened
  std::string modeName;

  IDeckLinkOutput *output = nullptr;
  bool audioEnabled = false;
  bool playing = false;

  // The card's own timing, from the mode it settled on.
  BMDTimeValue frameDuration = 0;
  BMDTimeScale timeScale = 0;
  BMDTimeValue nextDisplayTime = 0;

  struct CardFrame {
    IDeckLinkMutableVideoFrame *frame = nullptr;
    // Since SDK 15 a frame's memory is reached through this rather than from
    // the frame itself, bracketed by StartAccess/EndAccess -- the card may have
    // the buffer mapped, so writing to it is a period, not a pointer.
    IDeckLinkVideoBuffer *buffer = nullptr;
  };
  std::vector<CardFrame> frames;

  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  // No thread of its own: the card's completion callback *is* the clock, so
  // this is used in its pull form (takeLatest) rather than its push form.
  PhOutputSender sender;

  // The callback runs on the driver's thread while the tap is swapped from the
  // main thread and then destroyed. There is no PhOutputSender thread to park,
  // so the guard lives here.
  std::mutex audioMutex;
  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<int32_t> samples;

  std::atomic<uint64_t> displayed{0};
  std::atomic<uint64_t> lateOrDropped{0};

  // The card asking for its next frame, on the driver's thread.
  class Callback : public IDeckLinkVideoOutputCallback {
  public:
    explicit Callback(Impl &owner) : _owner(owner) {}

    HRESULT QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
    ULONG AddRef() override { return ++_refCount; }
    ULONG Release() override {
      const ULONG remaining = --_refCount;
      if (remaining == 0)
        delete this;
      return remaining;
    }

    HRESULT
    ScheduledFrameCompleted(IDeckLinkVideoFrame *completedFrame,
                            BMDOutputFrameCompletionResult result) override {
      _owner.displayed.fetch_add(1, std::memory_order_relaxed);
      if (result == bmdOutputFrameDisplayedLate ||
          result == bmdOutputFrameDropped)
        _owner.lateOrDropped.fetch_add(1, std::memory_order_relaxed);

      for (auto &card : _owner.frames) {
        if (card.frame != completedFrame)
          continue;
        _owner.fill(card);
        _owner.schedule(card);
        break;
      }
      _owner.scheduleAudio();
      return S_OK;
    }

    HRESULT ScheduledPlaybackHasStopped() override { return S_OK; }

  private:
    Impl &_owner;
    std::atomic<ULONG> _refCount{1};
  };

  Callback *callback = nullptr;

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

  // Put the newest composited picture into one of the card's frames, or leave
  // it holding what it had. A genlocked output owes the wire a frame every
  // period, so "nothing new" means repeat -- never skip.
  void fill(CardFrame &card) {
    if (!card.buffer)
      return;
    int w = 0;
    int h = 0;
    const uint8_t *pixels = sender.takeLatest(w, h);
    if (!pixels || w != width || h != height)
      return;
    if (card.buffer->StartAccess(bmdBufferAccessWrite) != S_OK)
      return;
    void *destination = nullptr;
    if (card.buffer->GetBytes(&destination) == S_OK && destination)
      std::copy(pixels, pixels + static_cast<size_t>(w) * h * 4,
                static_cast<uint8_t *>(destination));
    card.buffer->EndAccess(bmdBufferAccessWrite);
  }

  void schedule(CardFrame &card) {
    if (!output || !card.frame)
      return;
    output->ScheduleVideoFrame(card.frame, nextDisplayTime, frameDuration,
                               timeScale);
    nextDisplayTime += frameDuration;
  }

  void scheduleAudio() {
    std::lock_guard lock(audioMutex);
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

    // 0 / 0 on a continuous stream means "after whatever is already
    // scheduled", which is what a live mix wants: these samples belong to now,
    // not to a position on a timeline.
    uint32_t written = 0;
    output->ScheduleAudioSamples(samples.data(), static_cast<uint32_t>(got), 0,
                                 0, &written);
  }
};

PhDeckLinkOutputTarget::PhDeckLinkOutputTarget(const std::string &deviceId,
                                               int width, int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->deviceName = deviceId;
  _impl->signalWidth = width;
  _impl->signalHeight = height;
}

PhDeckLinkOutputTarget::~PhDeckLinkOutputTarget() { close(); }

PhOutputTargetCaps PhDeckLinkOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true; // SDI embeds audio in the same signal
  // The card's clock drives presentation: its completion callback asks for the
  // next frame rather than being handed one.
  caps.providesClock = true;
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

  const int w = _impl->signalWidth > 0 ? _impl->signalWidth : 1920;
  const int h = _impl->signalHeight > 0 ? _impl->signalHeight : 1080;
  const BMDDisplayMode mode =
      chooseMode(*_impl->output, w, h, &_impl->modeName, &_impl->frameDuration,
                 &_impl->timeScale);
  if (mode == bmdModeUnknown || _impl->frameDuration <= 0 ||
      _impl->timeScale <= 0) {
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

  // A queue of frames rather than one: scheduled playback hands each back once
  // it has been displayed, and there must already be another behind it or the
  // wire runs dry.
  for (int i = 0; i < kFrameQueueDepth; ++i) {
    Impl::CardFrame card;
    if (_impl->output->CreateVideoFrame(w, h, w * 4, bmdFormat8BitBGRA,
                                        bmdFrameFlagDefault,
                                        &card.frame) != S_OK ||
        card.frame->QueryInterface(IID_IDeckLinkVideoBuffer,
                                   reinterpret_cast<void **>(&card.buffer)) !=
            S_OK) {
      PH_LOG_ERROR("PhantomDeckLink: could not create a writable video frame");
      phDeckLinkRelease(card.buffer);
      phDeckLinkRelease(card.frame);
      close();
      return false;
    }
    _impl->frames.push_back(card);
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

  _impl->callback = new Impl::Callback(*_impl);
  _impl->output->SetScheduledFrameCompletionCallback(_impl->callback);

  // Preroll: the queue has to be full before playback starts, or the first
  // completion arrives with nothing behind it.
  _impl->nextDisplayTime = 0;
  for (auto &card : _impl->frames)
    _impl->schedule(card);
  if (_impl->output->StartScheduledPlayback(0, _impl->timeScale, 1.0) != S_OK) {
    PH_LOG_ERROR("PhantomDeckLink: could not start playback on '{}'",
                 _impl->resolvedName);
    close();
    return false;
  }
  _impl->playing = true;

  PH_LOG_INFO("PhantomDeckLink: sending on '{}' ({})", _impl->resolvedName,
              _impl->modeName.empty() ? "unknown mode" : _impl->modeName);
  return true;
}

void PhDeckLinkOutputTarget::close() {
  if (!_impl)
    return;
  if (_impl->output) {
    if (_impl->playing) {
      // Stops the callback before the frames it refills are released.
      BMDTimeValue actualStop = 0;
      _impl->output->StopScheduledPlayback(0, &actualStop, _impl->timeScale);
      _impl->playing = false;
    }
    _impl->output->SetScheduledFrameCompletionCallback(nullptr);
    if (_impl->audioEnabled)
      _impl->output->DisableAudioOutput();
    _impl->output->DisableVideoOutput();
  }
  if (_impl->callback) {
    _impl->callback->Release();
    _impl->callback = nullptr;
  }
  for (auto &card : _impl->frames) {
    phDeckLinkRelease(card.buffer);
    phDeckLinkRelease(card.frame);
  }
  _impl->frames.clear();
  phDeckLinkRelease(_impl->output);
  _impl->audioEnabled = false;
  _impl->surface.reset();
  {
    std::lock_guard lock(_impl->audioMutex);
    _impl->tap = nullptr;
  }
}

void PhDeckLinkOutputTarget::setAudioTap(PhAudioTap *tap) {
  // The card's callback thread reads this, and the caller destroys the tap
  // right after handing over a null one.
  std::lock_guard lock(_impl->audioMutex);
  _impl->tap = tap;
}

void PhDeckLinkOutputTarget::present(
    PhLayerCompositor &compositor,
    const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->output || _impl->frames.empty())
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  const int w = _impl->signalWidth > 0 ? _impl->signalWidth : 1920;
  const int h = _impl->signalHeight > 0 ? _impl->signalHeight : 1080;
  if (!_impl->ensureSurface(*gs->getDevice(), w, h))
    return;

  // Give back what the card has finished reading before asking for more: the
  // mapping is undone here because it was made here.
  _impl->sender.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });

  // Every slot still held means the card has not taken what is already waiting.
  // Skipping before compositing means not paying for a picture nothing can
  // take.
  if (!_impl->surface->canDownloadBorrowed())
    return;

  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers))
    return;

  // Borrowed, not copied: the card's callback reads the transfer buffer
  // directly, so the 8 MB copy this used to make on the main thread is gone.
  const auto frame = _impl->surface->downloadBorrowed(*cb);
  if (frame.isValid())
    _impl->sender.submit(frame.pixels, w, h, frame.slot);
}

uint64_t PhDeckLinkOutputTarget::framesDisplayed() const {
  return _impl->displayed.load(std::memory_order_relaxed);
}

uint64_t PhDeckLinkOutputTarget::framesLate() const {
  return _impl->lateOrDropped.load(std::memory_order_relaxed);
}

std::string PhDeckLinkOutputTarget::describe() const {
  if (_impl->resolvedName.empty())
    return "DeckLink";
  std::string desc = "DeckLink \"" + _impl->resolvedName + "\"";
  if (!_impl->modeName.empty())
    desc += " — " + _impl->modeName;
  return desc;
}

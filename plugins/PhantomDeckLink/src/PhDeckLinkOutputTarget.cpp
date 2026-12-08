#include "PhDeckLinkOutputTarget.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <core/PhYuvConversion.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <output/PhOutputSender.hpp>
#include "PhDeckLinkApi.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int kMaxAudioFramesPerWrite = 4096;

// Five frames absorb a short editor/GPU scheduling hiccup without starving the
// hardware queue. The two extra periods are much cheaper than a visible drop.
constexpr int kFrameQueueDepth = 5;

// A row of v210 as the card lays it out: 48 pixels to 128 bytes.
int v210RowBytes(int width) { return (width + 47) / 48 * 128; }

bool isYuv(BMDPixelFormat format) {
  return format == bmdFormat8BitYUV || format == bmdFormat10BitYUV;
}

// What an HDR signal says of itself, on every frame: the EOTF (CTA-861.3's
// numbering: 2 PQ, 3 HLG), BT.2020, and a mastering display of BT.2020 at
// 1000 cd/m2. Content light levels are left unknown (0): what the scenes
// will show is not known ahead.
bool stampHdrMetadata(IDeckLinkMutableVideoFrame &frame,
                      const PhColorSpace &signal) {
  IDeckLinkVideoFrameMutableMetadataExtensions *metadata = nullptr;
  if (frame.QueryInterface(IID_IDeckLinkVideoFrameMutableMetadataExtensions,
                           reinterpret_cast<void **>(&metadata)) != S_OK ||
      !metadata)
    return false;
  const int64_t eotf = signal.transfer == PhColorTransfer::Hlg ? 3 : 2;
  bool ok =
      metadata->SetInt(bmdDeckLinkFrameMetadataColorspace,
                       bmdColorspaceRec2020) == S_OK &&
      metadata->SetInt(bmdDeckLinkFrameMetadataHDRElectroOpticalTransferFunc,
                       eotf) == S_OK;
  const std::pair<BMDDeckLinkFrameMetadataID, double> values[] = {
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedX, 0.708},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesRedY, 0.292},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenX, 0.170},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesGreenY, 0.797},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueX, 0.131},
      {bmdDeckLinkFrameMetadataHDRDisplayPrimariesBlueY, 0.046},
      {bmdDeckLinkFrameMetadataHDRWhitePointX, 0.3127},
      {bmdDeckLinkFrameMetadataHDRWhitePointY, 0.3290},
      {bmdDeckLinkFrameMetadataHDRMaxDisplayMasteringLuminance, 1000.0},
      {bmdDeckLinkFrameMetadataHDRMinDisplayMasteringLuminance, 0.0001},
      {bmdDeckLinkFrameMetadataHDRMaximumContentLightLevel, 0.0},
      {bmdDeckLinkFrameMetadataHDRMaximumFrameAverageLightLevel, 0.0}};
  for (const auto &[id, value] : values)
    ok = metadata->SetFloat(id, value) == S_OK && ok;
  metadata->Release();
  if (ok)
    frame.SetFlags(frame.GetFlags() | bmdFrameContainsHDRMetadata);
  return ok;
}

} // namespace

struct PhDeckLinkOutputTarget::Impl {
  int signalWidth = 0;
  int signalHeight = 0;
  int rowBytes = 0;
  std::string deviceName;   // requested, empty = first available
  std::string resolvedName; // what was actually opened
  std::string requestedOutputFormat = "Auto";
  std::string requestedPixelFormat = "Auto";
  std::string modeName;
  BMDDisplayMode displayMode = bmdModeUnknown;
  BMDPixelFormat pixelFormat = bmdFormatUnspecified;
  // What the signal carries, from outputColor() at open: SDR, or PQ / HLG on
  // BT.2020, which goes out as 10-bit YUV from a 10-bit surface with the HDR
  // metadata on every frame.
  PhColorSpace signal;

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
    uint64_t generation = 0;
  };
  std::vector<CardFrame> frames;
  bool rp188 = false; // output enabled with RP 188
  uint64_t sourceGeneration = 0;

  // YUV conversion is deliberately kept off the DeckLink completion callback.
  // That callback is the hardware clock and must get the next frame scheduled
  // promptly; a slow conversion there shows up directly as a late frame.
  std::jthread yuvConverter;
  std::mutex convertedMutex;
  std::vector<uint8_t> convertedPixels;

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
  std::atomic<uint64_t> sourceFramesPrepared{0};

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
    // Keep one compositor/readback format. BGRA output copies this directly;
    // YUV output converts it while filling the card's staging frame. An HDR
    // signal needs all ten bits a channel, which BGRA would band.
    texture->setFormat(signal.isHdr() ? PhGpuTextureFormat::RGB10A2
                                      : PhGpuTextureFormat::BGRA8);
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

  bool initializeBlack(CardFrame &card) {
    if (!card.buffer || card.buffer->StartAccess(bmdBufferAccessWrite) != S_OK)
      return false;
    void *bytes = nullptr;
    bool initialized = card.buffer->GetBytes(&bytes) == S_OK && bytes;
    if (initialized && pixelFormat == bmdFormat8BitBGRA) {
      std::memset(bytes, 0, static_cast<size_t>(rowBytes) * signalHeight);
      auto *pixels = static_cast<uint8_t *>(bytes);
      for (int y = 0; y < signalHeight; ++y)
        for (int x = 0; x < signalWidth; ++x)
          pixels[static_cast<size_t>(y) * rowBytes + x * 4 + 3] = 255;
    } else if (initialized && pixelFormat == bmdFormat8BitYUV) {
      auto *pixels = static_cast<uint8_t *>(bytes);
      for (int y = 0; y < signalHeight; ++y) {
        uint8_t *line = pixels + static_cast<size_t>(y) * rowBytes;
        for (int x = 0; x < signalWidth; x += 2) {
          line[x * 2] = 128;
          line[x * 2 + 1] = 16;
          line[x * 2 + 2] = 128;
          line[x * 2 + 3] = 16;
        }
      }
    } else if (initialized && pixelFormat == bmdFormat10BitYUV) {
      // v210 black, the padding past the picture included: words of
      // Cb Y Cr and Y Cb Y alternate, at 512 and 64.
      constexpr uint32_t kChromaLuma = 512 | 64 << 10 | 512 << 20;
      constexpr uint32_t kLumaChroma = 64 | 512 << 10 | 64 << 20;
      auto *words = static_cast<uint32_t *>(bytes);
      const size_t count = static_cast<size_t>(rowBytes) * signalHeight / 4;
      for (size_t word = 0; word < count; ++word)
        words[word] = word % 2 == 0 ? kChromaLuma : kLumaChroma;
    } else {
      initialized = false;
    }
    card.buffer->EndAccess(bmdBufferAccessWrite);
    return initialized;
  }

  // Put the newest composited picture into one of the card's frames. Each card
  // remembers the source generation it contains, so a still image is copied at
  // most once into each queue slot instead of every hardware tick.
  void fill(CardFrame &card) {
    if (!card.buffer)
      return;

    if (isYuv(pixelFormat)) {
      std::lock_guard lock(convertedMutex);
      if (convertedPixels.empty() || card.generation == sourceGeneration)
        return;
      if (card.buffer->StartAccess(bmdBufferAccessWrite) != S_OK)
        return;
      void *destination = nullptr;
      const bool copied = card.buffer->GetBytes(&destination) == S_OK &&
                          destination &&
                          convertedPixels.size() ==
                              static_cast<size_t>(rowBytes) * signalHeight;
      if (copied)
        std::memcpy(destination, convertedPixels.data(),
                    convertedPixels.size());
      card.buffer->EndAccess(bmdBufferAccessWrite);
      if (copied)
        card.generation = sourceGeneration;
      return;
    }

    int w = 0;
    int h = 0;
    bool changed = false;
    const uint8_t *pixels = sender.takeLatest(w, h, &changed);
    if (!pixels || w != width || h != height)
      return;
    if (changed)
      ++sourceGeneration;
    if (card.generation == sourceGeneration)
      return;
    if (card.buffer->StartAccess(bmdBufferAccessWrite) != S_OK)
      return;
    void *destination = nullptr;
    bool copied = false;
    if (card.buffer->GetBytes(&destination) == S_OK && destination) {
      if (pixelFormat == bmdFormat8BitBGRA) {
        std::memcpy(destination, pixels, static_cast<size_t>(rowBytes) * h);
        copied = true;
      }
    }
    card.buffer->EndAccess(bmdBufferAccessWrite);
    if (copied) {
      card.generation = sourceGeneration;
      if (changed)
        sourceFramesPrepared.fetch_add(1, std::memory_order_relaxed);
    }
  }

  void runYuvConverter(std::stop_token stop) {
    const size_t convertedBytes = static_cast<size_t>(rowBytes) * signalHeight;
    std::vector<uint8_t> staging(convertedBytes);
    // Both sides of the swap must own a full-sized buffer. Leaving the
    // published side empty makes `staging` empty after the first swap, so every
    // later conversion receives a zero-sized/null destination and the picture
    // freezes on frame one.
    {
      std::lock_guard lock(convertedMutex);
      convertedPixels.resize(convertedBytes);
    }
    // BT.601 for standard definition and BT.709 above, as the mode's own
    // colorspace is, and BT.2020 for an HDR signal; SDI and HDMI YCbCr are
    // video range.
    PhYuvEncoding encoding;
    encoding.matrix = signal.primaries == PhColorPrimaries::BT2020
                          ? PhYuvMatrix::BT2020
                          : phGuessYuvMatrix(signalWidth, signalHeight);
    encoding.fullRange = false;
    // The surface is RGB10A2 for an HDR signal, BGRA otherwise.
    const auto convert = [&](const uint8_t *pixels, int w, int h) {
      if (pixelFormat == bmdFormat8BitYUV)
        return phConvertBgraToUyvy(pixels, w * 4, staging.data(), rowBytes, w,
                                   h, encoding);
      if (signal.isHdr())
        return phConvertRgb10a2ToV210(pixels, w * 4, staging.data(), rowBytes,
                                      w, h, encoding);
      return phConvertBgraToV210(pixels, w * 4, staging.data(), rowBytes, w, h,
                                 encoding);
    };
    while (!stop.stop_requested()) {
      int w = 0;
      int h = 0;
      bool changed = false;
      const uint8_t *pixels = sender.takeLatest(w, h, &changed);
      if (!changed) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      if (!pixels || w != signalWidth || h != signalHeight)
        continue;
      if (!convert(pixels, w, h))
        continue;

      std::lock_guard lock(convertedMutex);
      convertedPixels.swap(staging);
      ++sourceGeneration;
      sourceFramesPrepared.fetch_add(1, std::memory_order_relaxed);
    }
  }

  // RP 188 on the frame: the label at the moment it will be shown, which is
  // the queue's length after now.
  std::mutex timecodeMutex;
  std::shared_ptr<PhTimecodeSensor> timecode;
  void stampTimecode(CardFrame &card) {
    std::shared_ptr<PhTimecodeSensor> source;
    {
      std::lock_guard lock(timecodeMutex);
      source = timecode;
    }
    if (!source || !rp188)
      return;
    BMDTimeValue streamTime = 0;
    double speed = 0.0;
    int64_t ahead = 0;
    if (output->GetScheduledStreamTime(timeScale, &streamTime, &speed) ==
            S_OK &&
        timeScale > 0)
      ahead = (nextDisplayTime - streamTime) * 1'000'000'000 / timeScale;
    const auto at = phTimecodeAt(*source, PhFrameStamp::now() +
                                              std::max<int64_t>(0, ahead));
    if (!at)
      return;
    const PhTimecode &tc = at->frame.timecode;
    card.frame->SetTimecodeFromComponents(
        bmdTimecodeRP188Any, static_cast<uint8_t>(tc.hours()),
        static_cast<uint8_t>(tc.minutes()), static_cast<uint8_t>(tc.seconds()),
        static_cast<uint8_t>(tc.frames()),
        tc.isDropFrame() ? bmdTimecodeIsDropFrame : bmdTimecodeFlagDefault);
  }

  void schedule(CardFrame &card) {
    if (!output || !card.frame)
      return;
    stampTimecode(card);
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
                                               const std::string &outputFormat,
                                               const std::string &pixelFormat,
                                               int preferredWidth,
                                               int preferredHeight)
    : _impl(std::make_unique<Impl>()) {
  _impl->deviceName = deviceId;
  _impl->requestedOutputFormat = outputFormat.empty() ? "Auto" : outputFormat;
  _impl->requestedPixelFormat = pixelFormat.empty() ? "Auto" : pixelFormat;
  _impl->signalWidth = preferredWidth;
  _impl->signalHeight = preferredHeight;
}

PhDeckLinkOutputTarget::PhDeckLinkOutputTarget(const std::string &deviceId,
                                               int width, int height)
    : PhDeckLinkOutputTarget(deviceId, "Auto", "Auto", width, height) {}

PhDeckLinkOutputTarget::~PhDeckLinkOutputTarget() { close(); }

PhOutputTargetCaps PhDeckLinkOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true; // SDI embeds audio in the same signal
  // The card's clock drives presentation: its completion callback asks for the
  // next frame rather than being handed one.
  caps.providesClock = true;
  // No window-system work happens here. Keeping compositing/readback on the
  // output worker prevents editor UI and main-loop load from pacing SDI.
  caps.requiresMainThread = false;
  return caps;
}

bool PhDeckLinkOutputTarget::open() {
  if (_impl->output)
    return true;
  const std::string requestedDevice =
      _impl->deviceName == "Auto" ? std::string() : _impl->deviceName;
  _impl->output = phDeckLinkOpenOutput(requestedDevice, &_impl->resolvedName);
  if (!_impl->output) {
    PH_LOG_ERROR("PhantomDeckLink: no output device{}",
                 _impl->deviceName.empty()
                     ? std::string()
                     : " named '" + _impl->deviceName + "'");
    return false;
  }

  const int preferredWidth = _impl->signalWidth > 0 ? _impl->signalWidth : 1920;
  const int preferredHeight =
      _impl->signalHeight > 0 ? _impl->signalHeight : 1080;
  // HDR goes out as 10-bit YUV: eight bits band PQ and HLG visibly.
  _impl->signal = phOutputColorSpace(outputColor());
  std::string pixelFormat = _impl->requestedPixelFormat;
  constexpr const char *kTenBitYuv = "10-bit YUV 4:2:2";
  if (_impl->signal.isHdr() &&
      phDeckLinkPixelFormatFromString(pixelFormat) != bmdFormat10BitYUV) {
    if (pixelFormat != "Auto")
      PH_LOG_WARN("PhantomDeckLink: HDR is sent as {}, not as the {} chosen",
                  kTenBitYuv, pixelFormat);
    pixelFormat = kTenBitYuv;
  }
  PhDeckLinkOutputModeInfo mode;
  if (!phDeckLinkResolveOutputMode(*_impl->output, _impl->requestedOutputFormat,
                                   pixelFormat, preferredWidth, preferredHeight,
                                   mode, _impl->pixelFormat)) {
    PH_LOG_ERROR("PhantomDeckLink: '{}' does not support output format '{}' "
                 "with pixel format '{}'",
                 _impl->resolvedName, _impl->requestedOutputFormat,
                 pixelFormat);
    phDeckLinkRelease(_impl->output);
    return false;
  }
  _impl->displayMode = mode.mode;
  _impl->modeName = mode.name;
  _impl->signalWidth = mode.width;
  _impl->signalHeight = mode.height;
  _impl->frameDuration = mode.frameDuration;
  _impl->timeScale = mode.timeScale;
  _impl->rowBytes = _impl->pixelFormat == bmdFormat10BitYUV
                        ? v210RowBytes(_impl->signalWidth)
                        : _impl->signalWidth *
                              (_impl->pixelFormat == bmdFormat8BitYUV ? 2 : 4);

  // RP 188 where the mode takes it, so a timecode can ride along; a mode
  // that refuses it still sends pictures.
  _impl->rp188 = _impl->output->EnableVideoOutput(_impl->displayMode,
                                                  bmdVideoOutputRP188) == S_OK;
  if (!_impl->rp188 &&
      _impl->output->EnableVideoOutput(_impl->displayMode,
                                       bmdVideoOutputFlagDefault) != S_OK) {
    PH_LOG_ERROR("PhantomDeckLink: could not enable video output on '{}'",
                 _impl->resolvedName);
    phDeckLinkRelease(_impl->output);
    return false;
  }

  // A queue of frames rather than one: scheduled playback hands each back once
  // it has been displayed, and there must already be another behind it or the
  // wire runs dry.
  _impl->frames.reserve(kFrameQueueDepth);
  for (int i = 0; i < kFrameQueueDepth; ++i) {
    Impl::CardFrame card;
    if (_impl->output->CreateVideoFrame(
            _impl->signalWidth, _impl->signalHeight, _impl->rowBytes,
            _impl->pixelFormat, bmdFrameFlagDefault, &card.frame) != S_OK ||
        card.frame->QueryInterface(IID_IDeckLinkVideoBuffer,
                                   reinterpret_cast<void **>(&card.buffer)) !=
            S_OK ||
        !_impl->initializeBlack(card)) {
      PH_LOG_ERROR("PhantomDeckLink: could not create a writable video frame");
      phDeckLinkRelease(card.buffer);
      phDeckLinkRelease(card.frame);
      close();
      return false;
    }
    // Once a frame: the frames are reused, and the metadata stays with them.
    if (_impl->signal.isHdr() &&
        !stampHdrMetadata(*card.frame, _impl->signal) && i == 0)
      PH_LOG_WARN("PhantomDeckLink: '{}' takes no HDR metadata; a receiver "
                  "may take the signal for SDR",
                  _impl->resolvedName);
    _impl->frames.push_back(card);
  }

  // Audio is optional: a card that cannot take it still sends pictures. The
  // channel count is the mixer's, since that is what the tap will deliver.
  uint32_t channels = 2;
  if (auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>())
    channels = static_cast<uint32_t>(std::max(2, audio->channels()));
  if (_impl->output->EnableAudioOutput(bmdAudioSampleRate48kHz,
                                       bmdAudioSampleType32bitInteger, channels,
                                       bmdAudioOutputStreamContinuous) == S_OK)
    _impl->audioEnabled = true;

  _impl->callback = new Impl::Callback(*_impl);
  _impl->output->SetScheduledFrameCompletionCallback(_impl->callback);

  if (isYuv(_impl->pixelFormat))
    _impl->yuvConverter = std::jthread(
        [this](std::stop_token stop) { _impl->runYuvConverter(stop); });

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

  PH_LOG_INFO("PhantomDeckLink: sending on '{}' ({}, {})", _impl->resolvedName,
              _impl->modeName.empty() ? "unknown mode" : _impl->modeName,
              phDeckLinkPixelFormatToString(_impl->pixelFormat));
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
  if (_impl->yuvConverter.joinable()) {
    _impl->yuvConverter.request_stop();
    _impl->yuvConverter.join();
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
  _impl->displayMode = bmdModeUnknown;
  _impl->pixelFormat = bmdFormatUnspecified;
  _impl->rowBytes = 0;
  _impl->sourceGeneration = 0;
  {
    std::lock_guard lock(_impl->convertedMutex);
    _impl->convertedPixels.clear();
  }
  _impl->sender.stop();
  if (_impl->surface)
    _impl->sender.collectReleased(
        [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  _impl->surface.reset();
  {
    std::lock_guard lock(_impl->audioMutex);
    _impl->tap = nullptr;
  }
}

void PhDeckLinkOutputTarget::setTimecodeSource(
    std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) {
  std::lock_guard lock(_impl->timecodeMutex);
  _impl->timecode = std::move(source);
}

void PhDeckLinkOutputTarget::setAudioTap(PhAudioTap *tap) {
  // The card's callback thread reads this, and the caller destroys the tap
  // right after handing over a null one.
  std::lock_guard lock(_impl->audioMutex);
  _impl->tap = tap;
}

void PhDeckLinkOutputTarget::present(PhOutputCompositor &compositor,
                                     const std::vector<PhOutputFeed> &layers) {
  if (!_impl->output || _impl->frames.empty())
    return;
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  const int w = _impl->signalWidth;
  const int h = _impl->signalHeight;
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
  if (!compositor.render(*cb, *_impl->surface, layers,
                         PhColor(0.0f, 0.0f, 0.0f, 1.0f), _impl->signal))
    return;

  // Borrowed, not copied: the card's callback reads the transfer buffer
  // directly, so no 8 MB copy is made on the main thread.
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

uint64_t PhDeckLinkOutputTarget::sourceFramesPrepared() const {
  return _impl->sourceFramesPrepared.load(std::memory_order_relaxed);
}

std::string PhDeckLinkOutputTarget::describe() const {
  if (_impl->resolvedName.empty())
    return "DeckLink";
  std::string desc = "DeckLink \"" + _impl->resolvedName + "\"";
  if (!_impl->modeName.empty())
    desc += " — " + _impl->modeName;
  if (_impl->pixelFormat != bmdFormatUnspecified)
    desc += " / " + phDeckLinkPixelFormatToString(_impl->pixelFormat);
  if (_impl->signal.isHdr())
    desc +=
        _impl->signal.transfer == PhColorTransfer::Pq ? " HDR PQ" : " HDR HLG";
  return desc;
}

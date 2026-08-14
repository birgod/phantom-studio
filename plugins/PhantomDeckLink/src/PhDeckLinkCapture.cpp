#include "PhDeckLinkCapture.hpp"
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <PhVideoFramePool.hpp>
#include <algorithm>
#include <atomic>
#include <mutex>

namespace {
// How much audio to hold when nobody is draining it. The card's clock is not
// ours, so without a ceiling a paused consumer would grow this forever.
constexpr int kAudioBacklogSeconds = 1;
constexpr int kAudioChannels = 2;
} // namespace

std::vector<PhDeckLinkDeviceInfo> phDeckLinkInputDevices() {
  return phDeckLinkDevices(IID_IDeckLinkInput);
}

// The card calls this from its own thread for every frame that arrives. COM's
// reference counting reaches Linux through the SDK's emulation, so it is
// implemented by hand -- there is no ComPtr here to do it.
class PhDeckLinkCaptureCallback : public IDeckLinkInputCallback {
public:
  explicit PhDeckLinkCaptureCallback(PhDeckLinkCapture::Impl &owner)
      : _owner(owner) {}

  HRESULT QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
  ULONG AddRef() override { return ++_refCount; }
  ULONG Release() override {
    const ULONG remaining = --_refCount;
    if (remaining == 0)
      delete this;
    return remaining;
  }

  HRESULT VideoInputFormatChanged(BMDVideoInputFormatChangedEvents,
                                  IDeckLinkDisplayMode *newMode,
                                  BMDDetectedVideoInputFormatFlags) override;
  HRESULT VideoInputFrameArrived(IDeckLinkVideoInputFrame *video,
                                 IDeckLinkAudioInputPacket *audio) override;

private:
  PhDeckLinkCapture::Impl &_owner;
  std::atomic<ULONG> _refCount{1};
};

struct PhDeckLinkCapture::Impl {
  std::string deviceName;
  std::string signal;
  IDeckLinkInput *input = nullptr;
  PhDeckLinkCaptureCallback *callback = nullptr;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  uint64_t frameCount = 0;
  // Buffers are recycled: a card produces a frame every field for as long as it
  // is running, and each one is megabytes.
  PhVideoFramePool pool;

  std::mutex audioMutex;
  std::vector<float> audio; // interleaved
  int audioRate = 48000;

  // What the card can actually do, asked rather than assumed. Older cards
  // capture YUV only and have no format detection, and guessing either one
  // makes EnableVideoInput fail with nothing to say about why.
  BMDPixelFormat pixelFormat = bmdFormat8BitBGRA;
  bool detectsFormat = false;

  void readCapabilities(BMDDisplayMode probeMode) {
    IDeckLinkProfileAttributes *attributes = nullptr;
    if (input->QueryInterface(IID_IDeckLinkProfileAttributes,
                              reinterpret_cast<void **>(&attributes)) == S_OK) {
      bool supported = false;
      if (attributes->GetFlag(BMDDeckLinkSupportsInputFormatDetection,
                              &supported) == S_OK)
        detectsFormat = supported;
      phDeckLinkRelease(attributes);
    }

    // BGRA costs no conversion anywhere, so it is asked for first; YUV is what
    // most cards actually capture.
    for (BMDPixelFormat candidate : {bmdFormat8BitBGRA, bmdFormat8BitYUV}) {
      bool supported = false;
      BMDDisplayMode actual = bmdModeUnknown;
      if (input->DoesSupportVideoMode(bmdVideoConnectionUnspecified, probeMode,
                                      candidate, bmdNoVideoInputConversion,
                                      bmdSupportedVideoModeDefault, &actual,
                                      &supported) == S_OK &&
          supported) {
        pixelFormat = candidate;
        return;
      }
    }
  }

  // Start (or restart) the streams at a display mode. Capture does not get to
  // choose what arrives, so the mode follows the signal rather than a setting.
  bool startStreams(BMDDisplayMode mode) {
    if (!input)
      return false;
    input->StopStreams();
    input->DisableVideoInput();
    const BMDVideoInputFlags flags =
        detectsFormat ? bmdVideoInputEnableFormatDetection
                      : bmdVideoInputFlagDefault;
    if (input->EnableVideoInput(mode, pixelFormat, flags) != S_OK)
      return false;
    input->EnableAudioInput(bmdAudioSampleRate48kHz,
                            bmdAudioSampleType32bitInteger, kAudioChannels);
    return input->StartStreams() == S_OK;
  }

  void takeVideo(IDeckLinkVideoInputFrame &frame) {
    if (frame.GetFlags() & bmdFrameHasNoInputSource)
      return; // nothing plugged in yet; the last good frame stays
    const long width = frame.GetWidth();
    const long height = frame.GetHeight();
    if (width <= 0 || height <= 0)
      return;

    // Since SDK 15 the pixels are reached through a buffer interface, bracketed
    // by StartAccess/EndAccess -- the card may have it mapped.
    IDeckLinkVideoBuffer *buffer = nullptr;
    if (frame.QueryInterface(IID_IDeckLinkVideoBuffer,
                             reinterpret_cast<void **>(&buffer)) != S_OK)
      return;

    PhVideoFrame published = pool.acquire(
        static_cast<int>(width), static_cast<int>(height), PhPixelFormat::BGRA8);
    bool filled = false;
    if (published.isValid() &&
        buffer->StartAccess(bmdBufferAccessRead) == S_OK) {
      void *bytes = nullptr;
      if (buffer->GetBytes(&bytes) == S_OK && bytes) {
        // The pool hands back a const view; filling it before publishing is the
        // one moment this frame is not shared with anyone.
        auto *pixels = const_cast<uint8_t *>(published.planeData[0]);
        const long rowBytes = frame.GetRowBytes();
        const auto *source = static_cast<const uint8_t *>(bytes);
        if (frame.GetPixelFormat() == bmdFormat8BitYUV)
          convertUYVY(source, rowBytes, width, height, pixels);
        else
          for (long y = 0; y < height; ++y)
            std::copy_n(source + y * rowBytes,
                        std::min<long>(rowBytes, width * 4),
                        pixels + y * width * 4);
        filled = true;
      }
      buffer->EndAccess(bmdBufferAccessRead);
    }
    phDeckLinkRelease(buffer);

    if (!filled)
      return;
    std::lock_guard lock(frameMutex);
    latest = std::move(published);
    ++frameCount;
  }

  // UYVY to BGRA. Most cards -- and every older one -- capture YUV only, so
  // refusing to convert would mean refusing to capture at all on them.
  //
  // On the CPU because this is already a CPU copy; a GPU resolve pass (the
  // shape PhYCoCgResolver uses) is the answer if this ever costs too much.
  static void convertUYVY(const uint8_t *source, long rowBytes, long width,
                          long height, uint8_t *destination) {
    auto clamp8 = [](int v) {
      return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    };
    for (long y = 0; y < height; ++y) {
      const uint8_t *row = source + y * rowBytes;
      uint8_t *out = destination + y * width * 4;
      // UYVY packs two pixels per four bytes: one chroma pair, two lumas.
      for (long x = 0; x + 1 < width; x += 2) {
        const int u = row[x * 2 + 0] - 128;
        const int y0 = row[x * 2 + 1] - 16;
        const int v = row[x * 2 + 2] - 128;
        const int y1 = row[x * 2 + 3] - 16;
        for (int i = 0; i < 2; ++i) {
          const int luma = 298 * (i == 0 ? y0 : y1);
          uint8_t *pixel = out + (x + i) * 4;
          pixel[0] = clamp8((luma + 516 * u + 128) >> 8);          // B
          pixel[1] = clamp8((luma - 100 * u - 208 * v + 128) >> 8); // G
          pixel[2] = clamp8((luma + 409 * v + 128) >> 8);           // R
          pixel[3] = 255;
        }
      }
    }
  }

  void takeAudio(IDeckLinkAudioInputPacket &packet) {
    void *bytes = nullptr;
    if (packet.GetBytes(&bytes) != S_OK || !bytes)
      return;
    const long samples = packet.GetSampleFrameCount();
    if (samples <= 0)
      return;

    const auto *source = static_cast<const int32_t *>(bytes);
    std::lock_guard lock(audioMutex);
    const size_t limit =
        static_cast<size_t>(kAudioBacklogSeconds) * audioRate * kAudioChannels;
    for (long i = 0; i < samples * kAudioChannels; ++i)
      audio.push_back(static_cast<float>(source[i]) / 2147483647.0f);
    if (audio.size() > limit)
      audio.erase(audio.begin(), audio.begin() + (audio.size() - limit));
  }
};

HRESULT PhDeckLinkCaptureCallback::VideoInputFormatChanged(
    BMDVideoInputFormatChangedEvents, IDeckLinkDisplayMode *newMode,
    BMDDetectedVideoInputFormatFlags) {
  if (!newMode)
    return S_OK;
  // What arrives is the source's decision, so the card is told to follow it.
  // Without this a capture shows nothing whenever the signal is not what was
  // guessed at open time.
  const char *name = nullptr;
  if (newMode->GetName(&name) == S_OK && name) {
    _owner.signal = name;
    free(const_cast<char *>(name));
  }
  _owner.startStreams(newMode->GetDisplayMode());
  return S_OK;
}

HRESULT PhDeckLinkCaptureCallback::VideoInputFrameArrived(
    IDeckLinkVideoInputFrame *video, IDeckLinkAudioInputPacket *audio) {
  if (video)
    _owner.takeVideo(*video);
  if (audio)
    _owner.takeAudio(*audio);
  return S_OK;
}

PhDeckLinkCapture::PhDeckLinkCapture() : _impl(std::make_unique<Impl>()) {}

PhDeckLinkCapture::~PhDeckLinkCapture() { close(); }

void PhDeckLinkCapture::setDeviceName(const std::string &name) {
  _impl->deviceName = name;
}

bool PhDeckLinkCapture::open() {
  if (_impl->input)
    return true;

  const std::string requested = _impl->deviceName;
  _impl->input = static_cast<IDeckLinkInput *>(
      phDeckLinkOpen(IID_IDeckLinkInput, requested, &_impl->deviceName));
  if (!_impl->input) {
    PH_LOG_WARN("PhantomDeckLink: no input device{}",
                requested.empty() ? std::string()
                                  : " named '" + requested + "'");
    return false;
  }

  _impl->callback = new PhDeckLinkCaptureCallback(*_impl);
  _impl->input->SetCallback(_impl->callback);

  // A starting guess only: format detection replaces it with whatever the
  // source is actually sending (on cards that can detect it).
  _impl->readCapabilities(bmdModeHD1080i50);
  if (!_impl->startStreams(bmdModeHD1080i50)) {
    PH_LOG_ERROR("PhantomDeckLink: could not start capture on '{}'",
                 _impl->deviceName);
    close();
    return false;
  }
  PH_LOG_INFO("PhantomDeckLink: capturing from '{}' ({}{})",
              _impl->deviceName,
              _impl->pixelFormat == bmdFormat8BitYUV ? "YUV" : "BGRA",
              _impl->detectsFormat ? ", auto format" : "");
  return true;
}

void PhDeckLinkCapture::close() {
  if (!_impl)
    return;
  if (_impl->input) {
    // The callback runs on the card's thread and touches Impl, so it is
    // detached before anything it reads goes away.
    _impl->input->StopStreams();
    _impl->input->SetCallback(nullptr);
    _impl->input->DisableAudioInput();
    _impl->input->DisableVideoInput();
    phDeckLinkRelease(_impl->input);
  }
  if (_impl->callback) {
    _impl->callback->Release();
    _impl->callback = nullptr;
  }
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
}

bool PhDeckLinkCapture::isCapturing() const { return _impl->input != nullptr; }

const std::string &PhDeckLinkCapture::deviceName() const {
  return _impl->deviceName;
}

std::string PhDeckLinkCapture::describeSignal() const { return _impl->signal; }

uint64_t PhDeckLinkCapture::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frameCount;
}

PhVideoFrame PhDeckLinkCapture::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

int PhDeckLinkCapture::readAudio(float *out, int frames, int channels) {
  if (!out || frames <= 0 || channels <= 0)
    return 0;
  std::lock_guard lock(_impl->audioMutex);
  const int available = static_cast<int>(_impl->audio.size()) / kAudioChannels;
  const int count = std::min(available, frames);
  for (int f = 0; f < count; ++f)
    for (int c = 0; c < channels; ++c) {
      const int source = std::min(c, kAudioChannels - 1);
      out[static_cast<size_t>(f) * channels + c] =
          _impl->audio[static_cast<size_t>(f) * kAudioChannels + source];
    }
  _impl->audio.erase(_impl->audio.begin(),
                     _impl->audio.begin() +
                         static_cast<size_t>(count) * kAudioChannels);
  return count;
}

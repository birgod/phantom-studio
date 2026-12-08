#include "PhDeckLinkCapture.hpp"

#include <core/PhArrivalClock.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <core/PhYuvConversion.hpp>
#include <video/PhVideoFramePool.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>

namespace {
// How much audio to hold when nobody is draining it. The card's clock is not
// ours, so without a ceiling a paused consumer would grow this forever.
constexpr int kAudioBacklogSeconds = 1;
constexpr int kAudioChannels = 2;

const std::array<uint8_t, 1024> &videoRange10To8() {
  static const std::array<uint8_t, 1024> table = [] {
    std::array<uint8_t, 1024> values{};
    for (size_t i = 0; i < values.size(); ++i) {
      const int video = std::clamp(static_cast<int>(i), 64, 940) - 64;
      values[i] = static_cast<uint8_t>((video * 255 + 438) / 876);
    }
    return values;
  }();
  return table;
}
// The timecode the signal carried with `frame`: RP 188 where there is one,
// else VITC, at the frame's own rate (its duration on a scale every broadcast
// rate divides: 8008 of 240000 is 30000/1001).
std::optional<PhTimecode> frameTimecode(IDeckLinkVideoInputFrame &frame) {
  constexpr BMDTimeScale kScale = 240000;
  BMDTimeValue time = 0;
  BMDTimeValue duration = 0;
  if (frame.GetStreamTime(&time, &duration, kScale) != S_OK || duration <= 0)
    return std::nullopt;
  float custom = 0.0f;
  const PhFrameRate rate = phFrameRateFromRatio(kScale, duration, &custom);
  for (const BMDTimecodeFormat format :
       {bmdTimecodeRP188Any, bmdTimecodeVITC}) {
    IDeckLinkTimecode *timecode = nullptr;
    if (frame.GetTimecode(format, &timecode) != S_OK || !timecode)
      continue;
    uint8_t h = 0, m = 0, s = 0, f = 0;
    const bool read = timecode->GetComponents(&h, &m, &s, &f) == S_OK;
    const BMDTimecodeFlags flags = timecode->GetFlags();
    BMDTimecodeUserBits bits = 0;
    timecode->GetTimecodeUserBits(&bits);
    phDeckLinkRelease(timecode);
    if (!read)
      continue;
    PhTimecode out(h, m, s, f, rate, (flags & bmdTimecodeIsDropFrame) != 0);
    out.setCustomFps(custom);
    out.setUserBits(bits);
    return out;
  }
  return std::nullopt;
}

} // namespace

#ifdef _MSC_VER
// This conversion runs once per captured pixel. Keep it optimized even when
// PhantomStudio itself is a Debug build, which is the common editor setup.
#pragma optimize("gt", on)
#endif
bool phDeckLinkConvertR210ToBgra(const uint8_t *source, long sourceRowBytes,
                                 long width, long height,
                                 uint8_t *destination) {
  if (!source || !destination || width <= 0 || height <= 0 ||
      sourceRowBytes < width * 4)
    return false;

  const auto &to8 = videoRange10To8();
  for (long y = 0; y < height; ++y) {
    const uint8_t *input = source + y * sourceRowBytes;
    uint8_t *output = destination + y * width * 4;
    for (long x = 0; x < width; ++x) {
      // r210 is byte-addressed big-endian even on little-endian Windows.
      const uint32_t packed = (static_cast<uint32_t>(input[0]) << 24) |
                              (static_cast<uint32_t>(input[1]) << 16) |
                              (static_cast<uint32_t>(input[2]) << 8) |
                              static_cast<uint32_t>(input[3]);
      output[0] = to8[packed & 0x3ff];
      output[1] = to8[(packed >> 10) & 0x3ff];
      output[2] = to8[(packed >> 20) & 0x3ff];
      output[3] = 0xff;
      input += 4;
      output += 4;
    }
  }
  return true;
}
#if defined(_MSC_VER) && defined(_DEBUG)
#pragma optimize("", off)
#endif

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

  HRESULT
  VideoInputFormatChanged(BMDVideoInputFormatChangedEvents,
                          IDeckLinkDisplayMode *newMode,
                          BMDDetectedVideoInputFormatFlags flags) override;
  HRESULT VideoInputFrameArrived(IDeckLinkVideoInputFrame *video,
                                 IDeckLinkAudioInputPacket *audio) override;

private:
  PhDeckLinkCapture::Impl &_owner;
  std::atomic<ULONG> _refCount{1};
};

struct PhDeckLinkCapture::Impl {
  std::string deviceName;
  std::string requestedInputConnection = "Auto";
  std::string requestedInputFormat = "Auto";
  std::string requestedPixelFormat = "Auto";
  std::string signal;
  // Keep the parent device and its configuration alive for the entire capture.
  // Some legacy cards lose their selected connector if either is released
  // immediately after QueryInterface/SetInt.
  IDeckLink *device = nullptr;
  IDeckLinkInput *input = nullptr;
  IDeckLinkConfiguration *configuration = nullptr;
  PhDeckLinkCaptureCallback *callback = nullptr;
  bool callbackInstalled = false;
  bool streamsStarted = false;
  std::atomic<bool> stopping{false};
  std::atomic<uint32_t> callbacksInFlight{0};
  std::mutex callbackMutex;
  std::condition_variable callbackFinished;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  uint64_t frameCount = 0;
  PhArrivalClock arrivals;
  // Buffers are recycled: a card produces a frame every field for as long as it
  // is running, and each one is megabytes.
  PhVideoFramePool pool;
  // Whether a YUV signal may be handed on as it came (UYVY, v210) rather than
  // converted for a pixel reader.
  std::atomic<bool> acceptPacked{false};
  std::atomic<bool> reportedNoInput{false};
  std::atomic<bool> reportedFirstFrame{false};
  std::atomic<bool> reportedUnsupportedPixelFormat{false};

  std::mutex audioMutex;
  std::vector<float> audio; // interleaved
  int audioRate = 48000;

  // What the card can actually do, asked rather than assumed. Older cards
  // capture YUV only and have no format detection, and guessing either one
  // makes EnableVideoInput fail with nothing to say about why.
  BMDPixelFormat pixelFormat = bmdFormat8BitBGRA;
  BMDVideoConnection inputConnection = bmdVideoConnectionUnspecified;
  bool detectsFormat = false;

  bool beginCallback() {
    callbacksInFlight.fetch_add(1, std::memory_order_acq_rel);
    if (!stopping.load(std::memory_order_acquire))
      return true;
    endCallback();
    return false;
  }

  void endCallback() {
    if (callbacksInFlight.fetch_sub(1, std::memory_order_acq_rel) == 1)
      callbackFinished.notify_all();
  }

  void readCapabilities() {
    IDeckLinkProfileAttributes *attributes = nullptr;
    if (input->QueryInterface(IID_IDeckLinkProfileAttributes,
                              reinterpret_cast<void **>(&attributes)) == S_OK) {
      PhDeckLinkBool supported = false;
      if (attributes->GetFlag(BMDDeckLinkSupportsInputFormatDetection,
                              &supported) == S_OK)
        detectsFormat = supported;
      phDeckLinkRelease(attributes);
    }
  }

  bool configureInputConnection() {
    inputConnection =
        phDeckLinkInputConnectionFromString(requestedInputConnection);
    if (inputConnection == bmdVideoConnectionUnspecified)
      return true;

    if (!configuration &&
        (device->QueryInterface(IID_IDeckLinkConfiguration,
                                reinterpret_cast<void **>(&configuration)) !=
             S_OK ||
         !configuration))
      return false;
    const bool configured =
        configuration->SetInt(bmdDeckLinkConfigVideoInputConnection,
                              static_cast<int64_t>(inputConnection)) == S_OK;
    // OBS selects embedded audio for this exact HDMI setup (value 1 in its
    // scene JSON). A failure here is non-fatal, matching OBS.
    configuration->SetInt(bmdDeckLinkConfigAudioInputConnection,
                          static_cast<int64_t>(bmdAudioConnectionEmbedded));
    int64_t appliedVideoConnection = 0;
    int64_t appliedAudioConnection = 0;
    configuration->GetInt(bmdDeckLinkConfigVideoInputConnection,
                          &appliedVideoConnection);
    configuration->GetInt(bmdDeckLinkConfigAudioInputConnection,
                          &appliedAudioConnection);
    PH_LOG_INFO("PhantomDeckLink: applied input connections video={}, audio={}",
                appliedVideoConnection, appliedAudioConnection);
    return configured;
  }

  bool resolveMode(const std::string &formatName,
                   const std::string &pixelFormatName,
                   BMDDisplayMode preferredMode,
                   PhDeckLinkInputModeInfo &resolvedMode,
                   BMDPixelFormat &resolvedPixelFormat) {
    IDeckLinkDisplayModeIterator *iterator = nullptr;
    if (!input || input->GetDisplayModeIterator(&iterator) != S_OK || !iterator)
      return false;

    std::vector<PhDeckLinkInputModeInfo> modes;
    IDeckLinkDisplayMode *displayMode = nullptr;
    while (iterator->Next(&displayMode) == S_OK) {
      PhDeckLinkInputModeInfo mode;
      mode.name = phDeckLinkModeName(*displayMode);
      mode.mode = displayMode->GetDisplayMode();
      mode.width = static_cast<int>(displayMode->GetWidth());
      mode.height = static_cast<int>(displayMode->GetHeight());
      displayMode->GetFrameRate(&mode.frameDuration, &mode.timeScale);
      modes.push_back(std::move(mode));
      phDeckLinkRelease(displayMode);
    }
    phDeckLinkRelease(iterator);

    const PhDeckLinkInputModeInfo *selected = nullptr;
    if (!formatName.empty() && formatName != "Auto") {
      const auto found =
          std::find_if(modes.begin(), modes.end(), [&](const auto &mode) {
            return mode.name == formatName;
          });
      if (found != modes.end())
        selected = &*found;
    } else {
      const auto preferred =
          std::find_if(modes.begin(), modes.end(), [&](const auto &mode) {
            return mode.mode == preferredMode;
          });
      if (preferred != modes.end())
        selected = &*preferred;
      else if (!modes.empty())
        selected = &modes.front();
    }
    if (!selected)
      return false;

    resolvedMode = *selected;
    resolvedPixelFormat = phDeckLinkPixelFormatFromString(pixelFormatName);
    if (resolvedPixelFormat == bmdFormatUnspecified)
      resolvedPixelFormat = bmdFormat8BitYUV;
    return true;
  }

  // Start (or restart) at the requested combination. Detection is also needed
  // for an explicit raster when its pixel format is Auto: HDMI may be RGB even
  // though the width, height and rate were selected manually.
  bool startStreams(BMDDisplayMode mode, BMDPixelFormat format) {
    if (!input)
      return false;
    if (streamsStarted)
      input->PauseStreams();
    reportedNoInput = false;
    reportedFirstFrame = false;
    reportedUnsupportedPixelFormat = false;
    pixelFormat = format;
    const BMDVideoInputFlags flags =
        detectsFormat && (requestedInputFormat == "Auto" ||
                          requestedPixelFormat == "Auto")
            ? bmdVideoInputEnableFormatDetection
            : bmdVideoInputFlagDefault;
    if (input->EnableVideoInput(mode, pixelFormat, flags) != S_OK)
      return false;
    if (!streamsStarted)
      input->EnableAudioInput(bmdAudioSampleRate48kHz,
                              bmdAudioSampleType16bitInteger, kAudioChannels);
    if (!callbackInstalled) {
      if (!callback || input->SetCallback(callback) != S_OK)
        return false;
      callbackInstalled = true;
    }
    if (streamsStarted)
      input->FlushStreams();
    if (input->StartStreams() != S_OK)
      return false;
    streamsStarted = true;
    return true;
  }

  bool followDetectedMode(IDeckLinkDisplayMode &detectedMode,
                          BMDDetectedVideoInputFormatFlags detectedFlags) {
    PhDeckLinkInputModeInfo mode;
    BMDPixelFormat format = bmdFormatUnspecified;
    const std::string modeName = phDeckLinkModeName(detectedMode);
    const std::string formatToResolve =
        requestedInputFormat == "Auto" ? modeName : requestedInputFormat;
    std::string detectedPixelFormat = requestedPixelFormat;
    if (detectedPixelFormat == "Auto") {
      if ((detectedFlags & bmdDetectedVideoInputRGB444) != 0) {
        detectedPixelFormat =
            (detectedFlags & (bmdDetectedVideoInput10BitDepth |
                              bmdDetectedVideoInput12BitDepth)) != 0
                ? "10-bit RGB 4:4:4"
                : "8-bit RGB 4:4:4";
      } else if ((detectedFlags & bmdDetectedVideoInputYCbCr422) != 0) {
        // Ten bits kept as ten: an HDR signal is never eight.
        detectedPixelFormat =
            (detectedFlags & (bmdDetectedVideoInput10BitDepth |
                              bmdDetectedVideoInput12BitDepth)) != 0
                ? "10-bit YUV 4:2:2"
                : "8-bit YUV 4:2:2";
      }
    }
    if (!resolveMode(formatToResolve, detectedPixelFormat,
                     detectedMode.GetDisplayMode(), mode, format))
      return false;
    PH_LOG_INFO("PhantomDeckLink: detected '{}' as {}; switching capture to {}",
                modeName, detectedPixelFormat,
                phDeckLinkPixelFormatToString(format));
    {
      std::lock_guard lock(frameMutex);
      signal = mode.name;
    }
    return startStreams(mode.mode, format);
  }

  void takeVideo(IDeckLinkVideoInputFrame &frame) {
    if (frame.GetFlags() & bmdFrameHasNoInputSource) {
      if (!reportedNoInput.exchange(true))
        PH_LOG_WARN("PhantomDeckLink: input status reports no signal on '{}' "
                    "via {} for '{}'; continuing to consume frames for "
                    "older-driver compatibility",
                    deviceName, requestedInputConnection, requestedInputFormat);
      // Some older cards/drivers set this flag while still supplying a usable
      // frame. OBS also consumes such frames, so keep the diagnostic but do
      // not starve MediaPlayer of updates.
    } else if (reportedNoInput.exchange(false)) {
      PH_LOG_INFO("PhantomDeckLink: input signal restored on '{}'", deviceName);
    }
    const long width = frame.GetWidth();
    const long height = frame.GetHeight();
    if (width <= 0 || height <= 0)
      return;

    IDeckLinkVideoBuffer *buffer = nullptr;
    if (frame.QueryInterface(IID_IDeckLinkVideoBuffer,
                             reinterpret_cast<void **>(&buffer)) != S_OK ||
        !buffer)
      return;

    // A YUV signal goes on as it came -- UYVY, or v210 for ten bits -- to a
    // consumer that uploads it to a texture (setAcceptCompressedVideo): the GPU
    // converts it there. Ten bits or an HDR (or BT.2020) signal for a pixel
    // reader take the same copy through the conversion that knows both, to
    // RGBA8 SDR: slower than the 8-bit kernel, but right.
    const BMDPixelFormat captured = frame.GetPixelFormat();
    const bool ycbcr =
        captured == bmdFormat8BitYUV || captured == bmdFormat10BitYUV;
    const PhColorSpace space = ycbcr ? colorSpaceOf(frame) : PhColorSpace{};
    const bool packed = ycbcr && acceptPacked;
    const bool decoded = ycbcr && !packed &&
                         (captured == bmdFormat10BitYUV ||
                          space != PhColorSpace{});
    const PhPixelFormat packedFormat = captured == bmdFormat10BitYUV
                                           ? PhPixelFormat::V210
                                           : PhPixelFormat::UYVY;
    std::shared_ptr<PhImage> packedImage;
    PhVideoFrame published;
    if (packed || decoded) {
      packedImage = pool.acquireImage(static_cast<int>(width),
                                      static_cast<int>(height), packedFormat);
      if (packedImage) {
        packedImage->setYuvEncoding(yuvEncodingOf(frame, width, height));
        packedImage->setColorSpace(space);
      }
    } else {
      published = pool.acquire(static_cast<int>(width),
                               static_cast<int>(height), PhPixelFormat::BGRA8);
    }
    bool filled = false;
    if ((packedImage || published.isValid()) &&
        buffer->StartAccess(bmdBufferAccessRead) == S_OK) {
      void *bytes = nullptr;
      if (buffer->GetBytes(&bytes) == S_OK && bytes) {
        const long rowBytes = frame.GetRowBytes();
        const auto *source = static_cast<const uint8_t *>(bytes);
        auto *pixels = packedImage
                           ? packedImage->data()
                           : const_cast<uint8_t *>(published.planeData[0]);
        if (packedImage) {
          // DeckLink pads v210 rows to 128 bytes; the image's are tight.
          const long packedRowBytes = static_cast<long>(
              phImageRowBytes(static_cast<int>(width), packedFormat));
          for (long y = 0; y < height; ++y)
            std::copy_n(source + y * rowBytes,
                        std::min<long>(rowBytes, packedRowBytes),
                        pixels + y * packedRowBytes);
          filled = true;
        } else if (captured == bmdFormat8BitYUV) {
          filled = convertUYVY(source, rowBytes, width, height,
                               yuvEncodingOf(frame, width, height), pixels);
        } else if (frame.GetPixelFormat() == bmdFormat8BitBGRA) {
          for (long y = 0; y < height; ++y)
            std::copy_n(source + y * rowBytes,
                        std::min<long>(rowBytes, width * 4),
                        pixels + y * width * 4);
          filled = true;
        } else if (frame.GetPixelFormat() == bmdFormat8BitARGB) {
          // DeckLink ARGB is A,R,G,B in memory; the engine's frame is BGRA8.
          filled = phConvertArgbToBgra(source, static_cast<int>(rowBytes),
                                       pixels, static_cast<int>(width * 4),
                                       static_cast<int>(width),
                                       static_cast<int>(height));
        } else if (frame.GetPixelFormat() == bmdFormat10BitRGB) {
          filled = phDeckLinkConvertR210ToBgra(source, rowBytes, width, height,
                                               pixels);
        } else if (!reportedUnsupportedPixelFormat.exchange(true)) {
          PH_LOG_ERROR(
              "PhantomDeckLink: unsupported captured pixel format '{}'",
              phDeckLinkPixelFormatToString(frame.GetPixelFormat()));
        }
      }
      buffer->EndAccess(bmdBufferAccessRead);
    }
    phDeckLinkRelease(buffer);

    if (!filled)
      return;
    if (packed) {
      published = phVideoFrameFromImage(packedImage);
    } else if (decoded) {
      auto rgba = pool.acquireImage(static_cast<int>(width),
                                    static_cast<int>(height),
                                    PhPixelFormat::RGBA8);
      if (!rgba || !phConvertYuvImage(*packedImage, *rgba))
        return;
      published = phVideoFrameFromImage(std::move(rgba));
    }
    published.timecode = frameTimecode(frame);
    const bool firstFrame = !reportedFirstFrame.exchange(true);
    // v210 has no luma byte to sample: its first frame reports no range.
    const bool sampled = published.format != PhPixelFormat::V210;
    uint8_t sampledMin = 255;
    uint8_t sampledMax = 0;
    if (firstFrame && sampled) {
      const uint8_t *pixels = published.planeData[0];
      const size_t pixelCount = static_cast<size_t>(width) * height;
      for (size_t pixel = 0; pixel < pixelCount; pixel += 256) {
        if (packed) { // a luma byte: every pixel's second
          sampledMin = std::min(sampledMin, pixels[pixel * 2 + 1]);
          sampledMax = std::max(sampledMax, pixels[pixel * 2 + 1]);
          continue;
        }
        for (size_t channel = 0; channel < 3; ++channel) {
          sampledMin = std::min(sampledMin, pixels[pixel * 4 + channel]);
          sampledMax = std::max(sampledMax, pixels[pixel * 4 + channel]);
        }
      }
    }
    std::lock_guard lock(frameMutex);
    published.sequence = frameCount + 1;
    published.captureTimeNs = arrivals.note(PhFrameStamp::now());
    latest = std::move(published);
    ++frameCount;
    if (firstFrame)
      PH_LOG_INFO("PhantomDeckLink: first input frame received from '{}' "
                  "({}x{}, {}{}, sampled {} {}..{})",
                  deviceName, width, height,
                  phDeckLinkPixelFormatToString(captured),
                  space.transfer == PhColorTransfer::Pq    ? ", HDR PQ"
                  : space.transfer == PhColorTransfer::Hlg ? ", HDR HLG"
                                                           : "",
                  !sampled ? "nothing" : packed ? "luma" : "RGB", sampledMin,
                  sampledMax);
  }

  // UYVY to BGRA, for a consumer that reads pixels. Most cards -- and every
  // older one -- capture YUV only, so refusing to convert would mean refusing
  // to capture at all on them. A texture takes the UYVY as it is instead and
  // has the GPU convert it (PhYuvResolver).
  static bool convertUYVY(const uint8_t *source, long rowBytes, long width,
                          long height, const PhYuvEncoding &encoding,
                          uint8_t *destination) {
    // SIMD conversion matters on input: unlike output, every captured YUV
    // frame must become the engine's BGRA texture before it can be published.
    return phConvertUyvyToBgra(source, static_cast<int>(rowBytes), destination,
                               static_cast<int>(width * 4),
                               static_cast<int>(width),
                               static_cast<int>(height), encoding);
  }

  // The signal's matrix. Standard definition is BT.601. Above it the frame's
  // metadata says, where the driver has it from the signal (BT.2020 for HDR
  // and wide-gamut sources), and BT.709 is what is left.
  static PhYuvEncoding yuvEncodingOf(IDeckLinkVideoInputFrame &frame,
                                     long width, long height) {
    PhYuvEncoding encoding;
    encoding.fullRange = false;
    encoding.matrix =
        phGuessYuvMatrix(static_cast<int>(width), static_cast<int>(height));
    if (encoding.matrix == PhYuvMatrix::BT601)
      return encoding;
    IDeckLinkVideoFrameMetadataExtensions *metadata = nullptr;
    if (frame.QueryInterface(IID_IDeckLinkVideoFrameMetadataExtensions,
                             reinterpret_cast<void **>(&metadata)) != S_OK ||
        !metadata)
      return encoding;
    int64_t colorspace = 0;
    if (metadata->GetInt(bmdDeckLinkFrameMetadataColorspace, &colorspace) ==
            S_OK &&
        colorspace == bmdColorspaceRec2020)
      encoding.matrix = PhYuvMatrix::BT2020;
    phDeckLinkRelease(metadata);
    return encoding;
  }

  // The light the frame's signal stands for, from the metadata the driver
  // keeps from the signal: BT.2020 primaries where its colorspace says so,
  // PQ or HLG where it carries HDR metadata (the EOTF numbers are CTA-861's:
  // 2 is ST 2084, 3 is HLG). Anything else is SDR BT.709.
  static PhColorSpace colorSpaceOf(IDeckLinkVideoInputFrame &frame) {
    PhColorSpace space;
    IDeckLinkVideoFrameMetadataExtensions *metadata = nullptr;
    if (frame.QueryInterface(IID_IDeckLinkVideoFrameMetadataExtensions,
                             reinterpret_cast<void **>(&metadata)) != S_OK ||
        !metadata)
      return space;
    int64_t value = 0;
    if (metadata->GetInt(bmdDeckLinkFrameMetadataColorspace, &value) == S_OK &&
        value == bmdColorspaceRec2020)
      space.primaries = PhColorPrimaries::BT2020;
    if ((frame.GetFlags() & bmdFrameContainsHDRMetadata) != 0 &&
        metadata->GetInt(bmdDeckLinkFrameMetadataHDRElectroOpticalTransferFunc,
                         &value) == S_OK) {
      if (value == 2)
        space.transfer = PhColorTransfer::Pq;
      else if (value == 3)
        space.transfer = PhColorTransfer::Hlg;
    }
    phDeckLinkRelease(metadata);
    return space;
  }

  void takeAudio(IDeckLinkAudioInputPacket &packet) {
    void *bytes = nullptr;
    if (packet.GetBytes(&bytes) != S_OK || !bytes)
      return;
    const long samples = packet.GetSampleFrameCount();
    if (samples <= 0)
      return;

    const auto *source = static_cast<const int16_t *>(bytes);
    std::lock_guard lock(audioMutex);
    const size_t limit =
        static_cast<size_t>(kAudioBacklogSeconds) * audioRate * kAudioChannels;
    for (long i = 0; i < samples * kAudioChannels; ++i)
      audio.push_back(static_cast<float>(source[i]) / 32767.0f);
    if (audio.size() > limit)
      audio.erase(audio.begin(), audio.begin() + (audio.size() - limit));
  }
};

HRESULT PhDeckLinkCaptureCallback::VideoInputFormatChanged(
    BMDVideoInputFormatChangedEvents, IDeckLinkDisplayMode *newMode,
    BMDDetectedVideoInputFormatFlags detectedFlags) {
  if (!newMode || !_owner.beginCallback())
    return S_OK;
  // What arrives is the source's decision, so the card is told to follow it.
  // Without this a capture shows nothing whenever the signal is not what was
  // guessed at open time.
  if (!_owner.followDetectedMode(*newMode, detectedFlags))
    PH_LOG_ERROR("PhantomDeckLink: could not follow detected input format '{}'",
                 phDeckLinkModeName(*newMode));
  _owner.endCallback();
  return S_OK;
}

HRESULT PhDeckLinkCaptureCallback::VideoInputFrameArrived(
    IDeckLinkVideoInputFrame *video, IDeckLinkAudioInputPacket *audio) {
  if (!_owner.beginCallback())
    return S_OK;
  if (video)
    _owner.takeVideo(*video);
  if (audio)
    _owner.takeAudio(*audio);
  _owner.endCallback();
  return S_OK;
}

PhDeckLinkCapture::PhDeckLinkCapture() : _impl(std::make_unique<Impl>()) {}

PhDeckLinkCapture::~PhDeckLinkCapture() { close(); }

void PhDeckLinkCapture::setDeviceName(const std::string &name) {
  _impl->deviceName = name.empty() ? "Auto" : name;
}

void PhDeckLinkCapture::setInputFormat(const std::string &format) {
  _impl->requestedInputFormat = format.empty() ? "Auto" : format;
}

const std::string &PhDeckLinkCapture::inputFormat() const {
  return _impl->requestedInputFormat;
}

void PhDeckLinkCapture::setInputConnection(const std::string &connection) {
  _impl->requestedInputConnection = connection.empty() ? "Auto" : connection;
}

const std::string &PhDeckLinkCapture::inputConnection() const {
  return _impl->requestedInputConnection;
}

void PhDeckLinkCapture::setPixelFormat(const std::string &format) {
  _impl->requestedPixelFormat = format.empty() ? "Auto" : format;
}

const std::string &PhDeckLinkCapture::pixelFormat() const {
  return _impl->requestedPixelFormat;
}

bool PhDeckLinkCapture::open() {
  if (_impl->input)
    return true;
  _impl->stopping.store(false, std::memory_order_release);

  const std::string requested = _impl->deviceName;
  const std::string requestedDevice =
      requested.empty() || requested == "Auto" ? std::string() : requested;
  _impl->device = phDeckLinkOpenDevice(IID_IDeckLinkInput, requestedDevice,
                                       &_impl->deviceName);
  if (!_impl->device ||
      _impl->device->QueryInterface(IID_IDeckLinkInput,
                                    reinterpret_cast<void **>(&_impl->input)) !=
          S_OK ||
      !_impl->input) {
    PH_LOG_WARN("PhantomDeckLink: no input device{}",
                requestedDevice.empty() ? std::string()
                                        : " named '" + requested + "'");
    phDeckLinkRelease(_impl->device);
    return false;
  }

  _impl->callback = new PhDeckLinkCaptureCallback(*_impl);

  _impl->readCapabilities();
  _impl->inputConnection =
      phDeckLinkInputConnectionFromString(_impl->requestedInputConnection);
  PhDeckLinkInputModeInfo mode;
  BMDPixelFormat pixelFormat = bmdFormatUnspecified;
  // Match Blackmagic's format-detection flow (and OBS): the mode is only a
  // bootstrap value until the callback reports the real signal. Older cards
  // do not reliably lock when auto detection is bootstrapped in an HD mode.
  const BMDDisplayMode preferredMode =
      _impl->requestedInputFormat == "Auto" ? bmdModeNTSC : bmdModeHD1080i50;
  if (!_impl->resolveMode(_impl->requestedInputFormat,
                          _impl->requestedPixelFormat, preferredMode, mode,
                          pixelFormat)) {
    PH_LOG_ERROR(
        "PhantomDeckLink: could not resolve capture mode on '{}' ({}, {}, {})",
        _impl->deviceName, _impl->requestedInputConnection,
        _impl->requestedInputFormat, _impl->requestedPixelFormat);
    close();
    return false;
  }
  // Match OBS's order on legacy hardware: connector selection must be the last
  // capability/configuration operation before EnableVideoInput.
  if (!_impl->configureInputConnection()) {
    PH_LOG_ERROR("PhantomDeckLink: could not select {} input on '{}'",
                 _impl->requestedInputConnection, _impl->deviceName);
    close();
    return false;
  }
  if (!_impl->startStreams(mode.mode, pixelFormat)) {
    PH_LOG_ERROR(
        "PhantomDeckLink: could not start capture on '{}' ({}, {}, {})",
        _impl->deviceName, _impl->requestedInputConnection,
        _impl->requestedInputFormat, _impl->requestedPixelFormat);
    close();
    return false;
  }
  if (_impl->requestedInputFormat != "Auto" || !_impl->detectsFormat) {
    std::lock_guard lock(_impl->frameMutex);
    _impl->signal = mode.name;
  }
  PH_LOG_INFO("PhantomDeckLink: capturing from '{}' via {} ({}, {}{})",
              _impl->deviceName, _impl->requestedInputConnection, mode.name,
              phDeckLinkPixelFormatToString(_impl->pixelFormat),
              _impl->detectsFormat && (_impl->requestedInputFormat == "Auto" ||
                                       _impl->requestedPixelFormat == "Auto")
                  ? ", auto format"
                  : "");
  return true;
}

void PhDeckLinkCapture::close() {
  if (!_impl)
    return;
  if (_impl->input) {
    // A current-API frame can be inside IDeckLinkVideoBuffer::StartAccess.
    // Stop accepting work and let that access finish before asking an older
    // driver to drain/detach its callback queue.
    _impl->stopping.store(true, std::memory_order_release);
    {
      std::unique_lock lock(_impl->callbackMutex);
      _impl->callbackFinished.wait(lock, [&] {
        return _impl->callbacksInFlight.load(std::memory_order_acquire) == 0;
      });
    }
    if (_impl->streamsStarted)
      _impl->input->StopStreams();
    _impl->streamsStarted = false;
    _impl->input->DisableVideoInput();
    _impl->input->DisableAudioInput();
    if (_impl->callbackInstalled)
      _impl->input->SetCallback(nullptr);
    _impl->callbackInstalled = false;
    phDeckLinkRelease(_impl->configuration);
    phDeckLinkRelease(_impl->input);
    phDeckLinkRelease(_impl->device);
  }
  if (_impl->callback) {
    _impl->callback->Release();
    _impl->callback = nullptr;
  }
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
  _impl->signal.clear();
}

bool PhDeckLinkCapture::isCapturing() const { return _impl->input != nullptr; }

const std::string &PhDeckLinkCapture::deviceName() const {
  return _impl->deviceName;
}

std::string PhDeckLinkCapture::describeSignal() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->signal;
}

uint64_t PhDeckLinkCapture::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frameCount;
}

PhVideoFrame PhDeckLinkCapture::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

void PhDeckLinkCapture::setAcceptCompressedVideo(bool accept) {
  _impl->acceptPacked = accept;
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

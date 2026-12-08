#include "PhAjaCapture.hpp"

#include <audio/PhLtc.hpp>
#include <core/PhArrivalClock.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <core/PhYuvConversion.hpp>
#include <os/PhThread.hpp>
#include <video/PhVideoFramePool.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr int kFrameQueueDepth = 3;
constexpr int kAudioBacklogSeconds = 1;
constexpr size_t kMaxAudioTransferBytes = 512 * 1024;

const char *pixelFormatName(NTV2FrameBufferFormat format) {
  if (format == NTV2_FBF_ARGB)
    return "BGRA";
  if (format == NTV2_FBF_10BIT_RGB)
    return "RGB10";
  if (format == NTV2_FBF_8BIT_YCBCR)
    return "YUV8";
  if (format == NTV2_FBF_10BIT_YCBCR)
    return "YUV10";
  return "Unknown";
}

std::string matrixName(PhYuvMatrix matrix) {
  if (matrix == PhYuvMatrix::BT601)
    return "BT.601";
  if (matrix == PhYuvMatrix::BT2020)
    return "BT.2020";
  return "BT.709";
}

NTV2InputSource chooseInputSource(CNTV2Card &card,
                                  const std::string &requestedSource,
                                  int legacyChannel) {
  NTV2InputSourceSet sources;
  NTV2DeviceGetSupportedInputSources(card.GetDeviceID(), sources,
                                     NTV2_IOKINDS_ALL);
  std::erase_if(sources, [](NTV2InputSource source) {
    return !NTV2_INPUT_SOURCE_IS_SDI(source) &&
           !NTV2_INPUT_SOURCE_IS_HDMI(source);
  });
  const bool automatic = requestedSource.empty() || requestedSource == "Auto";
  const NTV2InputSource requested = phAjaInputSourceFromString(requestedSource);
  if (!automatic)
    return sources.contains(requested) ? requested : NTV2_INPUTSOURCE_INVALID;

  const NTV2InputSource preferred =
      NTV2ChannelToInputSource(phAjaChannel(legacyChannel), NTV2_IOKINDS_SDI);
  // "Auto" means the connector carrying a valid signal, rather than merely
  // the first connector exposed by the card (normally SDI1).  Keep the legacy
  // channel as the tie-breaker when more than one input is live.
  if (sources.contains(preferred) &&
      NTV2_IS_VALID_VIDEO_FORMAT(card.GetInputVideoFormat(preferred)))
    return preferred;
  const auto live = std::find_if(
      sources.begin(), sources.end(), [&card](NTV2InputSource source) {
        return NTV2_IS_VALID_VIDEO_FORMAT(card.GetInputVideoFormat(source));
      });
  if (live != sources.end())
    return *live;
  if (sources.contains(preferred))
    return preferred;
  return sources.empty() ? NTV2_INPUTSOURCE_INVALID : *sources.begin();
}

NTV2AudioSystem audioSystemFor(CNTV2Card &card, NTV2Channel channel) {
  if (!card.features().CanDoAudioInput() ||
      card.features().GetNumAudioSystems() == 0)
    return NTV2_AUDIOSYSTEM_INVALID;
  if (card.features().GetNumAudioSystems() > static_cast<UWord>(channel))
    return NTV2ChannelToAudioSystem(channel);
  return NTV2_AUDIOSYSTEM_1;
}

} // namespace

std::vector<PhAjaDeviceInfo> phAjaInputDevices() {
  auto devices = phAjaDevices();
  std::erase_if(devices, [](const PhAjaDeviceInfo &device) {
    return !device.canCapture || device.inputCount <= 0;
  });
  return devices;
}

struct PhAjaCapture::Impl {
  std::string requestedReference;
  std::string resolvedReference;
  int channelIndex = 0;
  std::string requestedInputSource = "Auto";
  std::string requestedVideoFormat = "Auto";
  std::string requestedPixelFormat = "Auto";
  std::string signal;

  CNTV2Card card;
  NTV2Channel channel = NTV2_CHANNEL1;
  NTV2InputSource inputSource = NTV2_INPUTSOURCE_SDI1;
  NTV2VideoFormat videoFormat = NTV2_FORMAT_UNKNOWN;
  NTV2PixelFormat pixelFormat = NTV2_FBF_INVALID;
  // The signal's matrix, for a YCbCr frame buffer, and the light its RGB
  // stands for (from the VPID: PQ, HLG, BT.2020).
  PhYuvEncoding yuvEncoding;
  PhColorSpace colorSpace;
  NTV2AudioSystem audioSystem = NTV2_AUDIOSYSTEM_INVALID;
  bool acquired = false;

  int width = 0;
  int height = 0;
  int sourceStride = 0;
  int audioChannels = 0;
  double frameRate = 0.0;

  std::jthread captureThread;
  std::atomic_bool capturing{false};
  std::vector<uint8_t> transferVideo;
  std::vector<uint8_t> transferAudio;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  PhArrivalClock arrivals;
  uint64_t frames = 0;
  PhVideoFramePool pool;
  // Whether a YCbCr signal may be handed on as UYVY rather than BGRA.
  std::atomic_bool acceptPacked{false};

  std::mutex audioMutex;
  std::vector<float> audio;

  // The rate the signal's labels are read at, and the input they ride on.
  PhFrameRate timecodeRate = PhFrameRate::Fps_30;
  float timecodeCustomFps = 30.0f;

  // RP 188 off the frame just transferred: its bits are LTC's.
  std::optional<PhTimecode>
  frameTimecode(const AUTOCIRCULATE_TRANSFER &transfer) {
    NTV2_RP188 rp188;
    if (!transfer.GetFrameInfo().GetInputTimeCode(
            rp188, NTV2InputSourceToTimecodeIndex(inputSource)) ||
        !rp188.IsValid())
      return std::nullopt;
    const uint64_t bits = static_cast<uint64_t>(rp188.fLo) |
                          static_cast<uint64_t>(rp188.fHi) << 32;
    PhTimecode timecode;
    if (!phLtcUnpack(bits, timecode, timecodeRate))
      return std::nullopt;
    timecode.setCustomFps(timecodeCustomFps);
    return timecode;
  }

  // A YCbCr frame as the card sent it (UYVY, or v210 for ten bits) with the
  // signal's matrix and colour: for a consumer that uploads it to a texture
  // (setAcceptCompressedVideo), where the GPU converts it, and the copy is
  // half the bytes of BGRA or less.
  std::shared_ptr<PhImage> packedImage() {
    const PhPixelFormat format = pixelFormat == NTV2_FBF_10BIT_YCBCR
                                     ? PhPixelFormat::V210
                                     : PhPixelFormat::UYVY;
    auto image = pool.acquireImage(width, height, format);
    if (!image)
      return nullptr;
    image->setYuvEncoding(yuvEncoding);
    image->setColorSpace(colorSpace);
    const size_t rowBytes = std::min<size_t>(phImageRowBytes(width, format),
                                             static_cast<size_t>(sourceStride));
    const size_t imageStride = phImageRowBytes(width, format);
    for (int y = 0; y < height; ++y)
      std::copy_n(transferVideo.data() + static_cast<size_t>(y) * sourceStride,
                  rowBytes,
                  image->data() + static_cast<size_t>(y) * imageStride);
    return image;
  }

  void publishVideo(std::optional<PhTimecode> timecode = std::nullopt) {
    const bool ycbcr = pixelFormat == NTV2_FBF_8BIT_YCBCR ||
                       pixelFormat == NTV2_FBF_10BIT_YCBCR;
    if (ycbcr && acceptPacked) {
      if (auto image = packedImage())
        publish(phVideoFrameFromImage(std::move(image)), std::move(timecode));
      return;
    }
    // Ten bits, or an HDR (or BT.2020) signal, for a pixel reader: the
    // conversion that knows both, to RGBA8 SDR. Slower than the 8-bit kernel
    // below, but an HDR signal shown as SDR without it would be wrong.
    if (ycbcr &&
        (pixelFormat == NTV2_FBF_10BIT_YCBCR || colorSpace != PhColorSpace{})) {
      const auto packed = packedImage();
      auto rgba = pool.acquireImage(width, height, PhPixelFormat::RGBA8);
      if (packed && rgba && phConvertYuvImage(*packed, *rgba))
        publish(phVideoFrameFromImage(std::move(rgba)), std::move(timecode));
      return;
    }

    PhVideoFrame frame = pool.acquire(width, height, PhPixelFormat::BGRA8);
    if (!frame.isValid())
      return;
    auto *destination = const_cast<uint8_t *>(frame.planeData[0]);
    const int destinationStride = frame.planeStride[0];

    bool converted = false;
    if (pixelFormat == NTV2_FBF_ARGB) {
      for (int y = 0; y < height; ++y) {
        std::copy_n(transferVideo.data() +
                        static_cast<size_t>(y) * sourceStride,
                    static_cast<size_t>(width) * 4,
                    destination + static_cast<size_t>(y) * destinationStride);
        // HDMI carries RGB but no alpha.  AJA's direct RGB input route leaves
        // the ARGB frame-store alpha undefined (and commonly zero), while a
        // CSC-generated RGB frame happens to be opaque.  Phantom composites
        // BGRA using its alpha byte, so normalize capture frames regardless of
        // which hardware route produced them.
        auto *row = destination + static_cast<size_t>(y) * destinationStride;
        for (int x = 0; x < width; ++x)
          row[static_cast<size_t>(x) * 4 + 3] = 255;
      }
      converted = true;
    } else if (pixelFormat == NTV2_FBF_10BIT_RGB) {
      for (int y = 0; y < height; ++y) {
        const auto *source = reinterpret_cast<const uint32_t *>(
            transferVideo.data() + static_cast<size_t>(y) * sourceStride);
        auto *row = destination + static_cast<size_t>(y) * destinationStride;
        for (int x = 0; x < width; ++x) {
          // NTV2_FBF_10BIT_RGB packs R, G and B into bits 0..9, 10..19
          // and 20..29 respectively. Drop the two least-significant bits
          // while publishing the engine's BGRA8 frame.
          const uint32_t rgb = source[x];
          row[static_cast<size_t>(x) * 4 + 0] =
              static_cast<uint8_t>((rgb >> 22) & 0xff);
          row[static_cast<size_t>(x) * 4 + 1] =
              static_cast<uint8_t>((rgb >> 12) & 0xff);
          row[static_cast<size_t>(x) * 4 + 2] =
              static_cast<uint8_t>((rgb >> 2) & 0xff);
          row[static_cast<size_t>(x) * 4 + 3] = 255;
        }
      }
      converted = true;
    } else {
      converted =
          phConvertUyvyToBgra(transferVideo.data(), sourceStride, destination,
                              destinationStride, width, height, yuvEncoding);
    }
    if (converted)
      publish(std::move(frame), std::move(timecode));
  }

  void publish(PhVideoFrame frame, std::optional<PhTimecode> timecode) {
    std::lock_guard lock(frameMutex);
    frame.timecode = std::move(timecode);
    frame.ptsSec =
        frameRate > 0.0 ? static_cast<double>(frames) / frameRate : 0.0;
    frame.sequence = frames + 1;
    frame.captureTimeNs = arrivals.note(PhFrameStamp::now());
    latest = std::move(frame);
    ++frames;
  }

  void publishAudio(const AUTOCIRCULATE_TRANSFER &transfer) {
    if (audioChannels <= 0)
      return;
    const size_t bytes = std::min<size_t>(transfer.GetCapturedAudioByteCount(),
                                          transferAudio.size());
    const size_t sampleCount = bytes / sizeof(int32_t);
    const auto *samples =
        reinterpret_cast<const int32_t *>(transferAudio.data());

    std::lock_guard lock(audioMutex);
    audio.reserve(audio.size() + sampleCount);
    for (size_t i = 0; i < sampleCount; ++i)
      audio.push_back(static_cast<float>(samples[i]) / 2147483648.0f);
    const size_t limit = static_cast<size_t>(kAudioBacklogSeconds) * 48000 *
                         static_cast<size_t>(audioChannels);
    if (audio.size() > limit)
      audio.erase(audio.begin(), audio.begin() + (audio.size() - limit));
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("AJA capture");
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);

    AUTOCIRCULATE_TRANSFER transfer;
    transfer.SetVideoBuffer(reinterpret_cast<ULWord *>(transferVideo.data()),
                            static_cast<ULWord>(transferVideo.size()));
    if (!transferAudio.empty())
      transfer.SetAudioBuffer(reinterpret_cast<ULWord *>(transferAudio.data()),
                              static_cast<ULWord>(transferAudio.size()));

    while (!stop.stop_requested()) {
      AUTOCIRCULATE_STATUS status;
      card.AutoCirculateGetStatus(channel, status);
      if (status.IsRunning() && status.HasAvailableInputFrame()) {
        if (card.AutoCirculateTransfer(channel, transfer)) {
          publishVideo(frameTimecode(transfer));
          publishAudio(transfer);
        }
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }
};

PhAjaCapture::PhAjaCapture() : _impl(std::make_unique<Impl>()) {}

PhAjaCapture::~PhAjaCapture() { close(); }

void PhAjaCapture::setDeviceReference(const std::string &reference) {
  _impl->requestedReference = reference;
}

const std::string &PhAjaCapture::deviceReference() const {
  return _impl->resolvedReference.empty() ? _impl->requestedReference
                                          : _impl->resolvedReference;
}

void PhAjaCapture::setChannel(int channel) {
  _impl->channelIndex =
      std::clamp(channel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
}

int PhAjaCapture::channel() const { return _impl->channelIndex; }

void PhAjaCapture::setInputSource(const std::string &source) {
  _impl->requestedInputSource = source.empty() ? "Auto" : source;
}

void PhAjaCapture::setVideoFormat(const std::string &format) {
  _impl->requestedVideoFormat = format.empty() ? "Auto" : format;
}

void PhAjaCapture::setPixelFormat(const std::string &format) {
  _impl->requestedPixelFormat = format.empty() ? "Auto" : format;
}

bool PhAjaCapture::open() {
  if (_impl->capturing.load(std::memory_order_acquire))
    return true;
  if (!phAjaOpen(_impl->requestedReference, _impl->card,
                 &_impl->resolvedReference)) {
    PH_LOG_WARN("PhantomAJANTV2: no input device{}",
                _impl->requestedReference.empty()
                    ? std::string()
                    : " matching '" + _impl->requestedReference + "'");
    return false;
  }
  if (!_impl->card.features().CanDoCapture()) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not support capture",
                 _impl->resolvedReference);
    close();
    return false;
  }

  _impl->inputSource = chooseInputSource(
      _impl->card, _impl->requestedInputSource, _impl->channelIndex);
  if (!NTV2_IS_VALID_INPUT_SOURCE(_impl->inputSource)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not have input source '{}'",
                 _impl->resolvedReference, _impl->requestedInputSource);
    close();
    return false;
  }
  _impl->channel = NTV2InputSourceToChannel(_impl->inputSource);
  _impl->channelIndex = static_cast<int>(_impl->channel);
  if (!NTV2_IS_VALID_CHANNEL(_impl->channel) ||
      _impl->channelIndex >=
          static_cast<int>(_impl->card.features().GetNumFrameStores())) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no frame store for '{}'",
                 _impl->resolvedReference,
                 phAjaInputSourceToString(_impl->inputSource));
    close();
    return false;
  }

  if (!phAjaAcquire(_impl->card)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' is owned by another application",
                 _impl->resolvedReference);
    close();
    return false;
  }
  _impl->acquired = true;

  if (_impl->card.features().CanDoMultiFormat())
    _impl->card.SetMultiFormatMode(
        !NTV2_INPUT_SOURCE_IS_HDMI(_impl->inputSource));
  if (NTV2_INPUT_SOURCE_IS_SDI(_impl->inputSource) &&
      _impl->card.features().HasBiDirectionalSDI()) {
    _impl->card.SetSDITransmitEnable(_impl->channel, false);
    _impl->card.WaitForOutputVerticalInterrupt(NTV2_CHANNEL1, 10);
  }

  const NTV2VideoFormat detectedFormat =
      _impl->card.GetInputVideoFormat(_impl->inputSource);
  const bool automaticVideoFormat = _impl->requestedVideoFormat.empty() ||
                                    _impl->requestedVideoFormat == "Auto";
  _impl->videoFormat =
      automaticVideoFormat
          ? detectedFormat
          : phAjaVideoFormatFromString(_impl->requestedVideoFormat);
  if (!automaticVideoFormat &&
      (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat) ||
       !_impl->card.features().CanDoVideoFormat(_impl->videoFormat))) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not support video format '{}'",
                 _impl->resolvedReference, _impl->requestedVideoFormat);
    close();
    return false;
  }
  if (!automaticVideoFormat && NTV2_IS_VALID_VIDEO_FORMAT(detectedFormat) &&
      detectedFormat != _impl->videoFormat) {
    PH_LOG_WARN("PhantomAJANTV2: '{}' on {} is {}, expected {}",
                _impl->resolvedReference,
                phAjaInputSourceToString(_impl->inputSource),
                NTV2VideoFormatToString(detectedFormat, true),
                NTV2VideoFormatToString(_impl->videoFormat, true));
    close();
    return false;
  }
  if (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat)) {
    PH_LOG_WARN("PhantomAJANTV2: no valid signal on '{}' {}",
                _impl->resolvedReference,
                phAjaInputSourceToString(_impl->inputSource));
    close();
    return false;
  }

  bool inputIsRgb = false;
  bool hdmiConvertsToYuv = false;
  NTV2HDMIBitDepth inputBitDepth = NTV2_INVALID_HDMIBitDepth;
  if (NTV2_INPUT_SOURCE_IS_HDMI(_impl->inputSource)) {
    const ULWord hdmiVersion =
        NTV2DeviceGetHDMIVersion(_impl->card.GetDeviceID());
    NTV2LHIHDMIColorSpace color = NTV2_LHIHDMIColorSpaceYCbCr;
    const bool colorRead = _impl->card.GetHDMIInputColor(color, _impl->channel);
    inputIsRgb = color == NTV2_LHIHDMIColorSpaceRGB;
    const bool depthRead =
        _impl->card.GetHDMIInBitDepth(inputBitDepth, _impl->channel);
    PH_LOG_INFO("PhantomAJANTV2: {} HDMI status: version={}, color={} "
                "(read={}), depth={} (read={})",
                phAjaInputSourceToString(_impl->inputSource), hdmiVersion,
                inputIsRgb ? "RGB" : "YCbCr", colorRead,
                depthRead ? NTV2HDMIBitDepthToString(inputBitDepth, true)
                          : std::string("unknown"),
                depthRead);
    // First-generation HDMI widgets (including KONA LHi) convert RGB input to
    // YCbCr internally.  Their RGB output crosspoint is black even though the
    // HDMI status correctly reports an RGB signal.  OBS applies the same
    // HDMI-v1 exception when detecting its AJA capture pixel format.
    if (hdmiVersion == 1) {
      hdmiConvertsToYuv = true;
      inputIsRgb = false;
    }
  }
  const bool hasCsc =
      static_cast<UWord>(_impl->channel) < _impl->card.features().GetNumCSCs();
  const bool canUseRgb =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_ARGB) &&
      (inputIsRgb || hasCsc);
  const bool canUseRgb10 =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_10BIT_RGB) &&
      (inputIsRgb || hasCsc);
  const bool canUseYuv8 =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_8BIT_YCBCR) &&
      (!inputIsRgb || hasCsc);
  const bool canUseYuv10 =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_10BIT_YCBCR) &&
      (!inputIsRgb || hasCsc);
  // What the signal's VPID says it carries. An HDR one is captured in ten
  // bits when the choice is the capture's: eight would band its gradients.
  const NTV2VPIDColorimetry colorimetry =
      phAjaInputColorimetry(_impl->card, _impl->inputSource);
  _impl->colorSpace = phAjaColorSpace(
      colorimetry, phAjaInputTransfer(_impl->card, _impl->inputSource));
  const bool automaticPixelFormat = _impl->requestedPixelFormat.empty() ||
                                    _impl->requestedPixelFormat == "Auto";
  _impl->pixelFormat =
      automaticPixelFormat
          ? (inputIsRgb ? (inputBitDepth == NTV2_HDMI10Bit && canUseRgb10
                               ? NTV2_FBF_10BIT_RGB
                           : canUseRgb  ? NTV2_FBF_ARGB
                           : canUseYuv8 ? NTV2_FBF_8BIT_YCBCR
                                        : NTV2_FBF_INVALID)
                        : (_impl->colorSpace.isHdr() && canUseYuv10
                               ? NTV2_FBF_10BIT_YCBCR
                           : canUseYuv8 ? NTV2_FBF_8BIT_YCBCR
                           : canUseRgb  ? NTV2_FBF_ARGB
                                        : NTV2_FBF_INVALID))
          : phAjaOutputFormatFromString(_impl->requestedPixelFormat);
  if (hdmiConvertsToYuv && _impl->pixelFormat != NTV2_FBF_8BIT_YCBCR &&
      _impl->pixelFormat != NTV2_FBF_10BIT_YCBCR && canUseYuv8) {
    PH_LOG_WARN("PhantomAJANTV2: {} uses a first-generation HDMI widget; "
                "capturing '{}' as YUV8",
                phAjaInputSourceToString(_impl->inputSource),
                _impl->requestedPixelFormat);
    _impl->pixelFormat = NTV2_FBF_8BIT_YCBCR;
  }
  if (!NTV2_IS_VALID_FRAME_BUFFER_FORMAT(_impl->pixelFormat) ||
      (_impl->pixelFormat == NTV2_FBF_ARGB && !canUseRgb) ||
      (_impl->pixelFormat == NTV2_FBF_10BIT_RGB && !canUseRgb10) ||
      (_impl->pixelFormat == NTV2_FBF_8BIT_YCBCR && !canUseYuv8) ||
      (_impl->pixelFormat == NTV2_FBF_10BIT_YCBCR && !canUseYuv10) ||
      (_impl->pixelFormat != NTV2_FBF_ARGB &&
       _impl->pixelFormat != NTV2_FBF_10BIT_RGB &&
       _impl->pixelFormat != NTV2_FBF_8BIT_YCBCR &&
       _impl->pixelFormat != NTV2_FBF_10BIT_YCBCR)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' {} does not support capture pixel "
                 "format '{}'",
                 _impl->resolvedReference,
                 phAjaInputSourceToString(_impl->inputSource),
                 _impl->requestedPixelFormat);
    close();
    return false;
  }
  const NTV2FormatDescriptor descriptor(_impl->videoFormat, _impl->pixelFormat,
                                        NTV2_VANCMODE_OFF);
  if (!descriptor.IsValid()) {
    close();
    return false;
  }
  _impl->width = static_cast<int>(descriptor.GetRasterWidth());
  _impl->height = static_cast<int>(descriptor.GetRasterHeight(true));
  _impl->sourceStride = static_cast<int>(descriptor.GetBytesPerRow());
  _impl->frameRate =
      GetFramesPerSecond(GetNTV2FrameRateFromVideoFormat(_impl->videoFormat));
  {
    ULWord numerator = 0, denominator = 0;
    GetFramesPerSecond(GetNTV2FrameRateFromVideoFormat(_impl->videoFormat),
                       numerator, denominator);
    _impl->timecodeRate =
        phFrameRateFromRatio(numerator, denominator, &_impl->timecodeCustomFps);
  }

  _impl->card.EnableChannel(_impl->channel);
  _impl->card.SetVideoFormat(_impl->videoFormat, false, false, _impl->channel);
  _impl->card.SetVANCMode(NTV2_VANCMODE_OFF, _impl->channel);
  // Reference controls the device/output clock, not which connector is
  // captured.  Using the HDMI input as reference produces zero-filled DMA
  // frames on KONA LHi; AJA's capture sample also uses free-run here.
  _impl->card.SetReference(NTV2_REFERENCE_FREERUN);
  _impl->card.SetFrameBufferFormat(_impl->channel, _impl->pixelFormat);
  const bool frameIsRgb = NTV2_IS_FBF_RGB(_impl->pixelFormat);
  const NTV2OutputXptID sourceOutput =
      GetInputSourceOutputXpt(_impl->inputSource, false, inputIsRgb);
  _impl->yuvEncoding = phAjaYuvEncoding(_impl->videoFormat, colorimetry);
  bool routed = false;
  if (inputIsRgb != frameIsRgb) {
    phAjaConfigureCsc(_impl->card, _impl->channel, _impl->videoFormat);
    routed = _impl->card.Connect(GetCSCInputXptFromChannel(_impl->channel),
                                 sourceOutput) &&
             _impl->card.Connect(
                 GetFrameStoreInputXptFromChannel(_impl->channel),
                 GetCSCOutputXptFromChannel(_impl->channel, false, frameIsRgb));
  } else {
    routed = _impl->card.Connect(
        GetFrameStoreInputXptFromChannel(_impl->channel), sourceOutput);
  }
  if (!routed) {
    PH_LOG_ERROR("PhantomAJANTV2: could not route {} from {} to {} frame "
                 "store",
                 phAjaInputSourceToString(_impl->inputSource),
                 NTV2OutputCrosspointIDToString(sourceOutput, true),
                 frameIsRgb ? "RGB" : "YUV");
    close();
    return false;
  }
  if (NTV2_INPUT_SOURCE_IS_SDI(_impl->inputSource))
    _impl->card.SetSDIInLevelBtoLevelAConversion(_impl->channel, false);
  _impl->card.EnableInputInterrupt(_impl->channel);
  _impl->card.SubscribeInputVerticalEvent(_impl->channel);

  _impl->audioSystem = audioSystemFor(_impl->card, _impl->channel);
  if (NTV2_IS_VALID_AUDIO_SYSTEM(_impl->audioSystem)) {
    _impl->audioChannels =
        static_cast<int>(_impl->card.features().GetMaxAudioChannels());
    _impl->card.SetAudioSystemInputSource(
        _impl->audioSystem, NTV2InputSourceToAudioSource(_impl->inputSource),
        NTV2InputSourceToEmbeddedAudioInput(_impl->inputSource));
    _impl->card.SetNumberAudioChannels(
        static_cast<ULWord>(_impl->audioChannels), _impl->audioSystem);
    _impl->card.SetAudioRate(NTV2_AUDIO_48K, _impl->audioSystem);
    _impl->card.SetAudioBufferSize(NTV2_AUDIO_BUFFER_BIG, _impl->audioSystem);
    _impl->transferAudio.resize(kMaxAudioTransferBytes);
  }

  _impl->transferVideo.resize(descriptor.GetTotalBytes());
  _impl->card.AutoCirculateStop(_impl->channel);
  if (!_impl->card.AutoCirculateInitForInput(_impl->channel, kFrameQueueDepth,
                                             _impl->audioSystem,
                                             AUTOCIRCULATE_WITH_RP188) ||
      !_impl->card.AutoCirculateStart(_impl->channel)) {
    PH_LOG_ERROR("PhantomAJANTV2: could not start '{}' {}",
                 _impl->resolvedReference,
                 phAjaInputSourceToString(_impl->inputSource));
    close();
    return false;
  }

  _impl->signal = NTV2VideoFormatToString(_impl->videoFormat, true);
  if (_impl->colorSpace.transfer == PhColorTransfer::Pq)
    _impl->signal += " HDR PQ";
  else if (_impl->colorSpace.transfer == PhColorTransfer::Hlg)
    _impl->signal += " HDR HLG";
  if (_impl->colorSpace.primaries == PhColorPrimaries::BT2020)
    _impl->signal += " BT.2020";
  _impl->capturing.store(true, std::memory_order_release);
  _impl->captureThread =
      std::jthread([impl = _impl.get()](std::stop_token stop) {
        impl->run(std::move(stop));
      });
  // Which matrix makes the picture's RGB, and where.
  const std::string colour =
      !frameIsRgb ? matrixName(_impl->yuvEncoding.matrix)
      : inputIsRgb
          ? "RGB on the wire"
          : std::string(phAjaCscMatrix(_impl->videoFormat) == NTV2_Rec601Matrix
                            ? "BT.601"
                            : "BT.709") +
                " on the card";
  PH_LOG_INFO("PhantomAJANTV2: capturing '{}' {} ({}, {}, {})",
              _impl->resolvedReference,
              phAjaInputSourceToString(_impl->inputSource), _impl->signal,
              pixelFormatName(_impl->pixelFormat), colour);
  return true;
}

void PhAjaCapture::close() {
  if (!_impl)
    return;
  _impl->capturing.store(false, std::memory_order_release);
  if (_impl->captureThread.joinable()) {
    _impl->captureThread.request_stop();
    _impl->captureThread.join();
  }
  if (_impl->card.IsOpen()) {
    if (_impl->acquired) {
      _impl->card.AutoCirculateStop(_impl->channel);
      _impl->card.UnsubscribeInputVerticalEvent(_impl->channel);
      _impl->card.DisableChannel(_impl->channel);
      phAjaRelease(_impl->card);
    }
    _impl->card.Close();
  }
  _impl->acquired = false;
  _impl->transferVideo.clear();
  _impl->transferAudio.clear();
  {
    std::lock_guard lock(_impl->frameMutex);
    _impl->latest = {};
  }
  {
    std::lock_guard lock(_impl->audioMutex);
    _impl->audio.clear();
  }
}

bool PhAjaCapture::isOpen() const {
  return _impl->capturing.load(std::memory_order_acquire);
}

std::string PhAjaCapture::describeSignal() const { return _impl->signal; }

uint64_t PhAjaCapture::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frames;
}

PhVideoFrame PhAjaCapture::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

void PhAjaCapture::setAcceptCompressedVideo(bool accept) {
  _impl->acceptPacked = accept;
}

int PhAjaCapture::readAudio(float *out, int frames, int channels) {
  if (!out || frames <= 0 || channels <= 0 || _impl->audioChannels <= 0)
    return 0;
  std::lock_guard lock(_impl->audioMutex);
  const int available =
      static_cast<int>(_impl->audio.size()) / _impl->audioChannels;
  const int count = std::min(frames, available);
  for (int frame = 0; frame < count; ++frame)
    for (int channel = 0; channel < channels; ++channel) {
      const int source = std::min(channel, _impl->audioChannels - 1);
      out[static_cast<size_t>(frame) * channels + channel] =
          _impl->audio[static_cast<size_t>(frame) * _impl->audioChannels +
                       source];
    }
  _impl->audio.erase(_impl->audio.begin(),
                     _impl->audio.begin() +
                         static_cast<size_t>(count) * _impl->audioChannels);
  return count;
}

#include "PhAjaOutputTarget.hpp"

#include <PhEngine.hpp>
#include <audio/PhLtc.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhThread.hpp>
#include <output/PhOutputSender.hpp>
#include "PhAjaApi.hpp"
#include "PhAjaVideoConverter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

// AUTOCIRCULATE_STATUS::CanAcceptMoreOutputFrames deliberately keeps one
// device frame free.  The device range therefore has to be larger than the
// number of frames we want to preroll; using three for both values stalls at
// two queued frames and AutoCirculateStart is never reached.
constexpr int kDeviceFrameCount = 4;
constexpr int kPrerollFrameCount = 3;
static_assert(kDeviceFrameCount > kPrerollFrameCount);

NTV2AudioSystem outputAudioSystemFor(CNTV2Card &card, NTV2Channel channel) {
  if (!card.features().CanDoAudioOutput() ||
      card.features().GetNumAudioSystems() == 0)
    return NTV2_AUDIOSYSTEM_INVALID;
  if (card.features().GetNumAudioSystems() > static_cast<UWord>(channel))
    return NTV2ChannelToAudioSystem(channel);
  return NTV2_AUDIOSYSTEM_1;
}

const char *pixelFormatName(NTV2FrameBufferFormat format) {
  if (format == NTV2_FBF_ARGB)
    return "BGRA";
  if (format == NTV2_FBF_8BIT_YCBCR)
    return "YUV8";
  if (format == NTV2_FBF_10BIT_YCBCR)
    return "YUV10";
  return "Unknown";
}

} // namespace

struct PhAjaOutputTarget::Impl {
  std::string requestedReference;
  std::string resolvedReference;
  int channelIndex = 0;
  std::string requestedOutputDestination;
  std::string requestedVideoFormat;
  std::string requestedPixelFormat;

  CNTV2Card card;
  NTV2Channel channel = NTV2_CHANNEL1;
  NTV2OutputDestination outputDestination = NTV2_OUTPUTDESTINATION_INVALID;
  NTV2VideoFormat videoFormat = NTV2_FORMAT_UNKNOWN;
  NTV2FrameRate frameRate = NTV2_FRAMERATE_UNKNOWN;
  NTV2PixelFormat pixelFormat = NTV2_FBF_INVALID;
  NTV2AudioSystem audioSystem = NTV2_AUDIOSYSTEM_INVALID;
  bool acquired = false;
  // What the signal carries, from outputColor() at open: SDR, or PQ / HLG on
  // BT.2020, which goes out as 10-bit YCbCr from a 10-bit surface.
  PhColorSpace signal;
  bool hdmiHdr = false; // HDR InfoFrame enabled on an HDMI output

  int width = 0;
  int height = 0;
  int deviceStride = 0;
  int audioChannels = 0;
  std::string destinationName;
  std::string modeName;

  std::unique_ptr<PhGpuTexture> surface;
  PhOutputSender sender;
  std::jthread converterThread;
  std::jthread outputThread;
  std::atomic_bool outputting{false};
  std::atomic<uint64_t> transferred{0};
  std::atomic<uint64_t> failures{0};

  std::vector<uint8_t> black;
  PhAjaVideoConverter videoConverter;
  std::array<NTV2Buffer, 2> transferVideos;
  std::array<bool, 2> transferVideoLocked{};
  std::mutex videoMutex;
  int activeVideo = 0;
  int stagingVideo = 1;
  bool stagingVideoReady = false;

  std::mutex audioMutex;
  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<int32_t> audioSamples;

  bool ensureSurface(PhGpuDevice &device) {
    if (surface)
      return true;
    auto texture = device.newTexture();
    // An HDR signal needs all ten bits a channel; BGRA would band it.
    texture->setFormat(signal.isHdr() ? PhGpuTextureFormat::RGB10A2
                                      : PhGpuTextureFormat::BGRA8);
    texture->setSize(static_cast<uint32_t>(width),
                     static_cast<uint32_t>(height));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    return true;
  }

  // RP 188 on every SDI output: the label at the moment the frame will be
  // shown, after the frames already waiting on the card. The bits are LTC's
  // (RP 188 carries them as they are).
  std::mutex timecodeMutex;
  std::shared_ptr<PhTimecodeSensor> timecode;
  void addTimecode(AUTOCIRCULATE_TRANSFER &transfer, ULWord waiting) {
    std::shared_ptr<PhTimecodeSensor> source;
    {
      std::lock_guard lock(timecodeMutex);
      source = timecode;
    }
    if (!source || !NTV2_IS_VALID_NTV2FrameRate(frameRate))
      return;
    const int64_t ahead =
        static_cast<int64_t>(waiting * GetFrameTime(frameRate) * 1e9);
    const auto at = phTimecodeAt(*source, PhFrameStamp::now() + ahead);
    if (!at)
      return;
    const uint64_t bits = phLtcPack(at->frame.timecode);
    transfer.SetAllOutputTimeCodes(
        NTV2_RP188(0, static_cast<ULWord>(bits & 0xFFFFFFFFu),
                   static_cast<ULWord>(bits >> 32)));
  }

  void addAudio(AUTOCIRCULATE_TRANSFER &transfer) {
    std::lock_guard lock(audioMutex);
    if (audioChannels <= 0 || !NTV2_IS_VALID_NTV2FrameRate(frameRate))
      return;

    const int requested = static_cast<int>(GetAudioSamplesPerFrame(
        frameRate, NTV2_AUDIO_48K,
        static_cast<ULWord>(transferred.load(std::memory_order_relaxed))));
    if (requested <= 0)
      return;

    audioSamples.assign(static_cast<size_t>(requested) * audioChannels, 0);
    if (tap) {
      const int sourceChannels = tap->channels();
      const int available = std::min(tap->available(), requested);
      if (sourceChannels > 0 && available > 0) {
        interleaved.resize(static_cast<size_t>(available) * sourceChannels);
        const int frames = tap->read(interleaved.data(), available);
        for (int frame = 0; frame < frames; ++frame)
          for (int channel = 0; channel < audioChannels; ++channel) {
            const int source = std::min(channel, sourceChannels - 1);
            const float sample = std::clamp(
                interleaved[static_cast<size_t>(frame) * sourceChannels +
                            source],
                -1.0f, 1.0f);
            audioSamples[static_cast<size_t>(frame) * audioChannels + channel] =
                static_cast<int32_t>(sample * 2147483647.0f);
          }
      }
    }
    transfer.SetAudioBuffer(
        reinterpret_cast<ULWord *>(audioSamples.data()),
        static_cast<ULWord>(audioSamples.size() * sizeof(int32_t)));
  }

  void runConverter(std::stop_token stop) {
    PhThread::setCurrentThreadName("AJA conversion");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Normal);

    while (!stop.stop_requested()) {
      int frameWidth = 0;
      int frameHeight = 0;
      bool newFrame = false;
      const uint8_t *pixels =
          sender.takeLatest(frameWidth, frameHeight, &newFrame);
      if (!newFrame) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      if (!pixels || frameWidth != width || frameHeight != height)
        continue;

      const void *converted = pixels;
      size_t convertedBytes = static_cast<size_t>(width) * height * 4;
      if (pixelFormat != NTV2_FBF_ARGB) {
        if (!videoConverter.convert(pixels)) {
          failures.fetch_add(1, std::memory_order_relaxed);
          continue;
        }
        converted = videoConverter.data();
        convertedBytes = videoConverter.size();
      }

      // Only this short copy is synchronized. The expensive color conversion
      // stays off the card-clock thread, while the other locked buffer remains
      // immutable for the synchronous DMA in run().
      std::lock_guard lock(videoMutex);
      std::memcpy(transferVideos[stagingVideo].GetHostPointer(), converted,
                  convertedBytes);
      stagingVideoReady = true;
    }
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("AJA output");
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);

    uint64_t preroll = 0;
    while (!stop.stop_requested()) {
      AUTOCIRCULATE_STATUS status;
      card.AutoCirculateGetStatus(channel, status);
      if (!status.CanAcceptMoreOutputFrames()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }

      NTV2Buffer *video = nullptr;
      {
        std::lock_guard lock(videoMutex);
        if (stagingVideoReady) {
          std::swap(activeVideo, stagingVideo);
          stagingVideoReady = false;
        }
        video = &transferVideos[activeVideo];
      }

      AUTOCIRCULATE_TRANSFER transfer;
      transfer.SetVideoBuffer(
          reinterpret_cast<ULWord *>(video->GetHostPointer()),
          static_cast<ULWord>(video->GetByteCount()));
      addAudio(transfer);
      addTimecode(transfer, status.GetBufferLevel());

      if (card.AutoCirculateTransfer(channel, transfer)) {
        transferred.fetch_add(1, std::memory_order_relaxed);
        if (preroll < kPrerollFrameCount) {
          ++preroll;
          if (preroll == kPrerollFrameCount &&
              !card.AutoCirculateStart(channel)) {
            failures.fetch_add(1, std::memory_order_relaxed);
            PH_LOG_ERROR("PhantomAJANTV2: could not start AutoCirculate "
                         "playout on channel {}",
                         static_cast<int>(channel) + 1);
          }
        }
      } else {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
    }
    card.AutoCirculateStop(channel);
  }
};

PhAjaOutputTarget::PhAjaOutputTarget(const std::string &deviceReference,
                                     int legacyChannel,
                                     const std::string &outputDestination,
                                     const std::string &videoFormat,
                                     const std::string &pixelFormat)
    : _impl(std::make_unique<Impl>()) {
  _impl->requestedReference = deviceReference;
  _impl->channelIndex =
      std::clamp(legacyChannel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
  _impl->requestedOutputDestination = outputDestination;
  _impl->requestedVideoFormat = videoFormat;
  _impl->requestedPixelFormat = pixelFormat;
}

PhAjaOutputTarget::~PhAjaOutputTarget() { close(); }

PhOutputTargetCaps PhAjaOutputTarget::caps() const {
  PhOutputTargetCaps result;
  result.acceptsAudio = true;
  result.providesClock = true;
  result.requiresMainThread = false;
  return result;
}

bool PhAjaOutputTarget::open() {
  if (_impl->outputting.load(std::memory_order_acquire))
    return true;
  std::string deviceReference = _impl->requestedReference;
  if (deviceReference.empty() || deviceReference == "Auto") {
    const auto devices = phAjaOutputDevices();
    if (!devices.empty())
      deviceReference = devices.front().reference;
  }
  if (!phAjaOpen(deviceReference, _impl->card, &_impl->resolvedReference)) {
    PH_LOG_ERROR("PhantomAJANTV2: no output device{}",
                 _impl->requestedReference.empty()
                     ? std::string()
                     : " matching '" + _impl->requestedReference + "'");
    return false;
  }
  if (!_impl->card.features().CanDoPlayback()) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not support playback",
                 _impl->resolvedReference);
    close();
    return false;
  }

  NTV2OutputDestinations supportedDestinations;
  NTV2DeviceGetSupportedOutputDests(_impl->card.GetDeviceID(),
                                    supportedDestinations);
  const bool automaticDestination = _impl->requestedOutputDestination.empty() ||
                                    _impl->requestedOutputDestination == "Auto";
  _impl->outputDestination =
      automaticDestination
          ? NTV2ChannelToOutputDestination(phAjaChannel(_impl->channelIndex))
          : phAjaOutputDestinationFromString(_impl->requestedOutputDestination);
  if (automaticDestination &&
      !supportedDestinations.contains(_impl->outputDestination)) {
    _impl->outputDestination = NTV2_OUTPUTDESTINATION_INVALID;
    for (const NTV2OutputDestination destination : supportedDestinations)
      if (NTV2_OUTPUT_DEST_IS_SDI(destination) ||
          NTV2_OUTPUT_DEST_IS_HDMI(destination)) {
        _impl->outputDestination = destination;
        break;
      }
  }
  if (!NTV2_IS_VALID_OUTPUT_DEST(_impl->outputDestination) ||
      (!NTV2_OUTPUT_DEST_IS_SDI(_impl->outputDestination) &&
       !NTV2_OUTPUT_DEST_IS_HDMI(_impl->outputDestination)) ||
      !supportedDestinations.contains(_impl->outputDestination)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not have output destination '{}'",
                 _impl->resolvedReference,
                 _impl->requestedOutputDestination.empty()
                     ? std::string("Auto")
                     : _impl->requestedOutputDestination);
    close();
    return false;
  }
  _impl->channel = NTV2OutputDestinationToChannel(_impl->outputDestination);
  _impl->channelIndex = static_cast<int>(_impl->channel);
  _impl->destinationName =
      phAjaOutputDestinationToString(_impl->outputDestination);
  if (_impl->channelIndex >=
      static_cast<int>(_impl->card.features().GetNumFrameStores())) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no frame store for '{}'",
                 _impl->resolvedReference, _impl->destinationName);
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
    _impl->card.SetMultiFormatMode(true);
  if (NTV2_OUTPUT_DEST_IS_SDI(_impl->outputDestination) &&
      _impl->card.features().HasBiDirectionalSDI()) {
    _impl->card.SetSDITransmitEnable(_impl->channel, true);
    _impl->card.WaitForOutputVerticalInterrupt(NTV2_CHANNEL1, 10);
  }

  const bool automaticVideoFormat = _impl->requestedVideoFormat.empty() ||
                                    _impl->requestedVideoFormat == "Auto";
  _impl->videoFormat =
      automaticVideoFormat
          ? phAjaChooseVideoFormat(_impl->card, 1920, 1080)
          : phAjaVideoFormatFromString(_impl->requestedVideoFormat);
  if (!automaticVideoFormat &&
      (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat) ||
       !_impl->card.features().CanDoVideoFormat(_impl->videoFormat))) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' does not support video format '{}'",
                 _impl->resolvedReference, _impl->requestedVideoFormat);
    close();
    return false;
  }
  if (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no automatic 1920x1080 format",
                 _impl->resolvedReference);
    close();
    return false;
  }
  _impl->frameRate = GetNTV2FrameRateFromVideoFormat(_impl->videoFormat);

  const bool canUseRgb =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_ARGB) &&
      static_cast<UWord>(_impl->channel) < _impl->card.features().GetNumCSCs();
  const bool canUseYuv8 =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_8BIT_YCBCR);
  const bool canUseYuv10 =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_10BIT_YCBCR);
  const bool automaticOutputFormat = _impl->requestedPixelFormat.empty() ||
                                     _impl->requestedPixelFormat == "Auto";
  if (automaticOutputFormat)
    // YUV8 is the native, bandwidth-efficient wire path. A 1080p60 BGRA
    // frame is twice as large and some older cards (including Kona LHi) cannot
    // sustain that host DMA rate, even though the format is advertised.
    _impl->pixelFormat = canUseYuv8    ? NTV2_FBF_8BIT_YCBCR
                         : canUseRgb   ? NTV2_FBF_ARGB
                         : canUseYuv10 ? NTV2_FBF_10BIT_YCBCR
                                       : NTV2_FBF_INVALID;
  else
    _impl->pixelFormat =
        phAjaOutputFormatFromString(_impl->requestedPixelFormat);
  // HDR goes out as 10-bit YCbCr: eight bits band PQ and HLG visibly, and the
  // card's CSC (the RGB path) knows no BT.2020.
  _impl->signal = phOutputColorSpace(outputColor());
  if (_impl->signal.isHdr() && _impl->pixelFormat != NTV2_FBF_10BIT_YCBCR) {
    if (!canUseYuv10) {
      PH_LOG_ERROR("PhantomAJANTV2: '{}' output {} cannot send HDR: it has "
                   "no 10-bit YCbCr frame buffer",
                   _impl->resolvedReference, _impl->destinationName);
      close();
      return false;
    }
    if (!automaticOutputFormat)
      PH_LOG_WARN("PhantomAJANTV2: HDR is sent as YUV10, not as the {} "
                  "chosen",
                  _impl->requestedPixelFormat);
    _impl->pixelFormat = NTV2_FBF_10BIT_YCBCR;
  }
  const bool outputFormatSupported =
      _impl->card.features().CanDoFrameBufferFormat(_impl->pixelFormat) &&
      (_impl->pixelFormat != NTV2_FBF_ARGB || canUseRgb);
  if (!NTV2_IS_VALID_FRAME_BUFFER_FORMAT(_impl->pixelFormat) ||
      !outputFormatSupported) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' output {} does not support output "
                 "format '{}'",
                 _impl->resolvedReference, _impl->destinationName,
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
  _impl->deviceStride = static_cast<int>(descriptor.GetBytesPerRow());
  _impl->modeName = NTV2VideoFormatToString(_impl->videoFormat, true);

  _impl->card.DisableChannel(_impl->channel);
  _impl->card.SetVANCMode(NTV2_VANCMODE_OFF, _impl->channel);
  _impl->card.SetVideoFormat(_impl->videoFormat, false, false, _impl->channel);
  // The VPID the SDI output inserts says what the signal is; a receiver
  // takes an HDR signal it is not told about for SDR.
  const NTV2VPIDTransferCharacteristics transfer =
      _impl->signal.transfer == PhColorTransfer::Pq    ? NTV2_VPID_TC_PQ
      : _impl->signal.transfer == PhColorTransfer::Hlg ? NTV2_VPID_TC_HLG
                                                       : NTV2_VPID_TC_SDR_TV;
  const NTV2VPIDColorimetry colorimetry =
      _impl->signal.primaries == PhColorPrimaries::BT2020
          ? NTV2_VPID_Color_UHDTV
          : NTV2_VPID_Color_Rec709;
  _impl->card.SetFrameBufferFormat(_impl->channel, _impl->pixelFormat,
                                   AJA_RETAIL_DEFAULT, transfer, colorimetry,
                                   NTV2_VPID_Luminance_YCbCr);
  _impl->card.SetReference(NTV2_REFERENCE_FREERUN);
  // HDMI says it in its HDR InfoFrame instead (CTA-861.3): the EOTF, and a
  // mastering display of BT.2020 at 1000 cd/m2.
  if (NTV2_OUTPUT_DEST_IS_HDMI(_impl->outputDestination)) {
    const NTV2Channel hdmi = NTV2_CHANNEL1;
    _impl->card.EnableHDMIHDR(false, hdmi);
    if (_impl->signal.isHdr()) {
      HDRRegValues metadata;
      metadata.setBT2020();
      metadata.maxMasteringLuminance = 1000;
      metadata.electroOpticalTransferFunction =
          _impl->signal.transfer == PhColorTransfer::Hlg ? 0x03 : 0x02;
      _impl->hdmiHdr = _impl->card.SetHDRData(metadata, hdmi) &&
                       _impl->card.EnableHDMIHDR(true, hdmi);
      if (!_impl->hdmiHdr)
        PH_LOG_WARN("PhantomAJANTV2: '{}' takes no HDR InfoFrame on {}; the "
                    "display may show the signal as SDR",
                    _impl->resolvedReference, _impl->destinationName);
    }
  }
  if (NTV2_OUTPUT_DEST_IS_SDI(_impl->outputDestination))
    _impl->card.SetSDIOutputStandard(
        _impl->channel, GetNTV2StandardFromVideoFormat(_impl->videoFormat));
  const NTV2InputXptID destinationInput =
      GetOutputDestInputXpt(_impl->outputDestination);
  if (_impl->pixelFormat == NTV2_FBF_ARGB) {
    phAjaConfigureCsc(_impl->card, _impl->channel, _impl->videoFormat);
    _impl->card.Connect(
        GetCSCInputXptFromChannel(_impl->channel),
        GetFrameStoreOutputXptFromChannel(_impl->channel, true));
    _impl->card.Connect(destinationInput, GetCSCOutputXptFromChannel(
                                              _impl->channel, false, false));
  } else {
    _impl->card.Connect(destinationInput,
                        GetFrameStoreOutputXptFromChannel(_impl->channel));
  }
  _impl->card.EnableChannel(_impl->channel);
  _impl->card.SubscribeOutputVerticalEvent(_impl->channel);

  _impl->audioSystem = outputAudioSystemFor(_impl->card, _impl->channel);
  if (NTV2_IS_VALID_AUDIO_SYSTEM(_impl->audioSystem)) {
    int engineChannels = 2;
    if (auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>())
      engineChannels = std::max(2, audio->channels());
    _impl->audioChannels = std::min(
        engineChannels,
        static_cast<int>(_impl->card.features().GetMaxAudioChannels()));
    _impl->card.SetNumberAudioChannels(
        static_cast<ULWord>(_impl->audioChannels), _impl->audioSystem);
    _impl->card.SetAudioRate(NTV2_AUDIO_48K, _impl->audioSystem);
    _impl->card.SetAudioBufferSize(NTV2_AUDIO_BUFFER_BIG, _impl->audioSystem);
    if (NTV2_OUTPUT_DEST_IS_HDMI(_impl->outputDestination)) {
      _impl->card.SetHDMIOutAudioRate(NTV2_AUDIO_48K);
      _impl->card.SetHDMIOutAudioFormat(NTV2_AUDIO_FORMAT_LPCM);
      _impl->card.SetHDMIOutAudioSource8Channel(NTV2_AudioChannel1_8,
                                                _impl->audioSystem);
    } else {
      _impl->card.SetSDIOutputAudioSystem(_impl->channel, _impl->audioSystem);
      _impl->card.SetSDIOutputDS2AudioSystem(_impl->channel,
                                             _impl->audioSystem);
    }
    _impl->card.SetAudioLoopBack(NTV2_AUDIO_LOOPBACK_OFF, _impl->audioSystem);
  }

  const size_t transferBytes = descriptor.GetTotalBytes();
  for (auto &buffer : _impl->transferVideos)
    if (!buffer.Allocate(transferBytes, true)) {
      PH_LOG_ERROR("PhantomAJANTV2: could not allocate {}-byte DMA buffer",
                   transferBytes);
      close();
      return false;
    }
  // Opaque black in the surface's format: BGRA's alpha is its fourth byte,
  // RGB10A2's the word's top two bits.
  _impl->black.assign(static_cast<size_t>(_impl->width) * _impl->height * 4, 0);
  for (size_t i = 3; i < _impl->black.size(); i += 4)
    _impl->black[i] = _impl->signal.isHdr() ? 0xC0 : 255;
  if (_impl->pixelFormat != NTV2_FBF_ARGB &&
      !_impl->videoConverter.prepare(
          _impl->width, _impl->height, _impl->deviceStride,
          descriptor.GetTotalBytes(), _impl->pixelFormat,
          phAjaYuvEncoding(_impl->videoFormat, colorimetry),
          _impl->signal.isHdr())) {
    PH_LOG_ERROR("PhantomAJANTV2: could not prepare {} conversion",
                 pixelFormatName(_impl->pixelFormat));
    close();
    return false;
  }
  _impl->transferred.store(0, std::memory_order_relaxed);
  _impl->failures.store(0, std::memory_order_relaxed);
  if (_impl->pixelFormat == NTV2_FBF_ARGB) {
    for (auto &buffer : _impl->transferVideos) {
      std::memset(buffer.GetHostPointer(), 0, transferBytes);
      auto *pixels = static_cast<uint8_t *>(buffer.GetHostPointer());
      for (size_t i = 3;
           i < static_cast<size_t>(_impl->width) * _impl->height * 4; i += 4)
        pixels[i] = 255;
    }
  } else {
    if (!_impl->videoConverter.convert(_impl->black.data())) {
      PH_LOG_ERROR("PhantomAJANTV2: could not create initial {} frame",
                   pixelFormatName(_impl->pixelFormat));
      close();
      return false;
    }
    for (auto &buffer : _impl->transferVideos)
      std::memcpy(buffer.GetHostPointer(), _impl->videoConverter.data(),
                  _impl->videoConverter.size());
  }
  for (size_t i = 0; i < _impl->transferVideos.size(); ++i) {
    _impl->transferVideoLocked[i] =
        _impl->card.DMABufferLock(_impl->transferVideos[i], true);
    if (!_impl->transferVideoLocked[i])
      PH_LOG_WARN("PhantomAJANTV2: could not page-lock video DMA buffer {}; "
                  "high-frame-rate output may drop frames",
                  i);
  }

  _impl->card.AutoCirculateStop(_impl->channel);
  if (!_impl->card.AutoCirculateInitForOutput(_impl->channel, kDeviceFrameCount,
                                              _impl->audioSystem,
                                              AUTOCIRCULATE_WITH_RP188)) {
    PH_LOG_ERROR("PhantomAJANTV2: could not initialize '{}' output '{}'",
                 _impl->resolvedReference, _impl->destinationName);
    close();
    return false;
  }

  _impl->outputting.store(true, std::memory_order_release);
  _impl->converterThread =
      std::jthread([impl = _impl.get()](std::stop_token stop) {
        impl->runConverter(std::move(stop));
      });
  _impl->outputThread =
      std::jthread([impl = _impl.get()](std::stop_token stop) {
        impl->run(std::move(stop));
      });
  PH_LOG_INFO("PhantomAJANTV2: sending on '{}' {} ({}, {}{})",
              _impl->resolvedReference, _impl->destinationName, _impl->modeName,
              pixelFormatName(_impl->pixelFormat),
              !_impl->signal.isHdr()                          ? ""
              : _impl->signal.transfer == PhColorTransfer::Pq ? ", HDR PQ"
                                                              : ", HDR HLG");
  return true;
}

void PhAjaOutputTarget::close() {
  if (!_impl)
    return;
  _impl->outputting.store(false, std::memory_order_release);
  if (_impl->converterThread.joinable())
    _impl->converterThread.request_stop();
  if (_impl->outputThread.joinable()) {
    _impl->outputThread.request_stop();
    _impl->outputThread.join();
  }
  if (_impl->converterThread.joinable())
    _impl->converterThread.join();
  _impl->sender.stop();
  if (_impl->surface)
    _impl->sender.collectReleased(
        [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  if (_impl->card.IsOpen()) {
    if (_impl->acquired) {
      _impl->card.AutoCirculateStop(_impl->channel);
      // The next user of the connector starts from SDR, as this one did.
      if (_impl->hdmiHdr)
        _impl->card.EnableHDMIHDR(false, NTV2_CHANNEL1);
      for (size_t i = 0; i < _impl->transferVideos.size(); ++i)
        if (_impl->transferVideoLocked[i])
          _impl->card.DMABufferUnlock(_impl->transferVideos[i]);
      _impl->card.UnsubscribeOutputVerticalEvent(_impl->channel);
      _impl->card.DisableChannel(_impl->channel);
      phAjaRelease(_impl->card);
    }
    _impl->card.Close();
  }
  _impl->transferVideoLocked.fill(false);
  for (auto &buffer : _impl->transferVideos)
    buffer.Deallocate();
  _impl->activeVideo = 0;
  _impl->stagingVideo = 1;
  _impl->stagingVideoReady = false;
  _impl->acquired = false;
  _impl->hdmiHdr = false;
  {
    std::lock_guard lock(_impl->audioMutex);
    _impl->tap = nullptr;
  }
}

void PhAjaOutputTarget::present(PhOutputCompositor &compositor,
                                const std::vector<PhOutputFeed> &layers) {
  if (!_impl->outputting.load(std::memory_order_acquire))
    return;
  auto *gpuServer = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gpuServer || !gpuServer->getDevice() ||
      !_impl->ensureSurface(*gpuServer->getDevice()))
    return;

  _impl->sender.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  if (!_impl->surface->canDownloadBorrowed())
    return;

  auto commandBuffer = gpuServer->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid() ||
      !compositor.render(*commandBuffer, *_impl->surface, layers,
                         PhColor(0.0f, 0.0f, 0.0f, 1.0f), _impl->signal))
    return;
  const auto frame = _impl->surface->downloadBorrowed(*commandBuffer);
  if (frame.isValid())
    _impl->sender.submit(frame.pixels, _impl->width, _impl->height, frame.slot);
}

void PhAjaOutputTarget::setTimecodeSource(
    std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) {
  std::lock_guard lock(_impl->timecodeMutex);
  _impl->timecode = std::move(source);
}

void PhAjaOutputTarget::setAudioTap(PhAudioTap *tap) {
  std::lock_guard lock(_impl->audioMutex);
  _impl->tap = tap;
}

std::string PhAjaOutputTarget::describe() const {
  if (_impl->resolvedReference.empty())
    return "AJA NTV2";
  std::string result =
      "AJA \"" + _impl->resolvedReference + "\" " + _impl->destinationName;
  if (!_impl->modeName.empty())
    result += " — " + _impl->modeName;
  if (_impl->signal.isHdr())
    result +=
        _impl->signal.transfer == PhColorTransfer::Pq ? " HDR PQ" : " HDR HLG";
  return result;
}

uint64_t PhAjaOutputTarget::framesTransferred() const {
  return _impl->transferred.load(std::memory_order_relaxed);
}

uint64_t PhAjaOutputTarget::transferFailures() const {
  return _impl->failures.load(std::memory_order_relaxed);
}

#include "PhAjaCapture.hpp"

#include <PhLog.hpp>
#include <PhThread.hpp>
#include <PhVideoFramePool.hpp>
#include <libyuv/convert_argb.h>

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
  std::string signal;

  CNTV2Card card;
  NTV2Channel channel = NTV2_CHANNEL1;
  NTV2InputSource inputSource = NTV2_INPUTSOURCE_SDI1;
  NTV2VideoFormat videoFormat = NTV2_FORMAT_UNKNOWN;
  NTV2PixelFormat pixelFormat = NTV2_FBF_INVALID;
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
  uint64_t frames = 0;
  PhVideoFramePool pool;

  std::mutex audioMutex;
  std::vector<float> audio;

  void publishVideo() {
    PhVideoFrame frame = pool.acquire(width, height, PhPixelFormat::BGRA8);
    if (!frame.isValid())
      return;
    auto *destination = const_cast<uint8_t *>(frame.planeData[0]);
    const int destinationStride = frame.planeStride[0];

    bool converted = false;
    if (pixelFormat == NTV2_FBF_ARGB) {
      for (int y = 0; y < height; ++y)
        std::copy_n(transferVideo.data() +
                        static_cast<size_t>(y) * sourceStride,
                    static_cast<size_t>(width) * 4,
                    destination + static_cast<size_t>(y) * destinationStride);
      converted = true;
    } else {
      converted =
          libyuv::UYVYToARGB(transferVideo.data(), sourceStride, destination,
                             destinationStride, width, height) == 0;
    }
    if (!converted)
      return;

    std::lock_guard lock(frameMutex);
    frame.ptsSec =
        frameRate > 0.0 ? static_cast<double>(frames) / frameRate : 0.0;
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
          publishVideo();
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
  if (!_impl->card.features().CanDoCapture() ||
      _impl->channelIndex >=
          static_cast<int>(_impl->card.features().GetNumVideoInputs())) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no input channel {}",
                 _impl->resolvedReference, _impl->channelIndex + 1);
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

  _impl->channel = phAjaChannel(_impl->channelIndex);
  _impl->inputSource =
      NTV2ChannelToInputSource(_impl->channel, NTV2_IOKINDS_SDI);
  if (_impl->card.features().CanDoMultiFormat())
    _impl->card.SetMultiFormatMode(true);
  if (_impl->card.features().HasBiDirectionalSDI()) {
    _impl->card.SetSDITransmitEnable(_impl->channel, false);
    _impl->card.WaitForOutputVerticalInterrupt(NTV2_CHANNEL1, 10);
  }

  _impl->videoFormat = _impl->card.GetInputVideoFormat(_impl->inputSource);
  if (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat)) {
    PH_LOG_WARN("PhantomAJANTV2: no valid signal on '{}' input {}",
                _impl->resolvedReference, _impl->channelIndex + 1);
    close();
    return false;
  }

  const bool canUseRgb =
      _impl->card.features().CanDoFrameBufferFormat(NTV2_FBF_ARGB) &&
      static_cast<UWord>(_impl->channel) < _impl->card.features().GetNumCSCs();
  _impl->pixelFormat = canUseRgb ? NTV2_FBF_ARGB : NTV2_FBF_8BIT_YCBCR;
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

  _impl->card.DisableChannel(_impl->channel);
  _impl->card.SetVANCMode(NTV2_VANCMODE_OFF, _impl->channel);
  _impl->card.SetVideoFormat(_impl->videoFormat, false, false, _impl->channel);
  _impl->card.SetReference(NTV2_REFERENCE_FREERUN);
  _impl->card.SetFrameBufferFormat(_impl->channel, _impl->pixelFormat);
  if (_impl->pixelFormat == NTV2_FBF_ARGB) {
    _impl->card.Connect(GetCSCInputXptFromChannel(_impl->channel),
                        GetSDIInputOutputXptFromChannel(_impl->channel));
    _impl->card.Connect(
        GetFrameStoreInputXptFromChannel(_impl->channel),
        GetCSCOutputXptFromChannel(_impl->channel, false, true));
  } else {
    _impl->card.Connect(GetFrameStoreInputXptFromChannel(_impl->channel),
                        GetSDIInputOutputXptFromChannel(_impl->channel));
  }
  _impl->card.EnableChannel(_impl->channel);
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
                                             _impl->audioSystem, 0) ||
      !_impl->card.AutoCirculateStart(_impl->channel)) {
    PH_LOG_ERROR("PhantomAJANTV2: could not start '{}' input {}",
                 _impl->resolvedReference, _impl->channelIndex + 1);
    close();
    return false;
  }

  _impl->signal = NTV2VideoFormatToString(_impl->videoFormat, true);
  _impl->capturing.store(true, std::memory_order_release);
  _impl->captureThread =
      std::jthread([impl = _impl.get()](std::stop_token stop) {
        impl->run(std::move(stop));
      });
  PH_LOG_INFO("PhantomAJANTV2: capturing '{}' input {} ({}, {})",
              _impl->resolvedReference, _impl->channelIndex + 1, _impl->signal,
              _impl->pixelFormat == NTV2_FBF_ARGB ? "BGRA" : "UYVY");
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

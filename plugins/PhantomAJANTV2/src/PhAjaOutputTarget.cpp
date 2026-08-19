#include "PhAjaOutputTarget.hpp"
#include "PhAjaApi.hpp"

#include <PhAudioBus.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLog.hpp>
#include <PhOutputSender.hpp>
#include <PhThread.hpp>
#include <libyuv/convert_from_argb.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr int kFrameQueueDepth = 3;

NTV2AudioSystem outputAudioSystemFor(CNTV2Card &card, NTV2Channel channel) {
  if (!card.features().CanDoAudioOutput() ||
      card.features().GetNumAudioSystems() == 0)
    return NTV2_AUDIOSYSTEM_INVALID;
  if (card.features().GetNumAudioSystems() > static_cast<UWord>(channel))
    return NTV2ChannelToAudioSystem(channel);
  return NTV2_AUDIOSYSTEM_1;
}

} // namespace

struct PhAjaOutputTarget::Impl {
  std::string requestedReference;
  std::string resolvedReference;
  int channelIndex = 0;
  int signalWidth = 0;
  int signalHeight = 0;

  CNTV2Card card;
  NTV2Channel channel = NTV2_CHANNEL1;
  NTV2VideoFormat videoFormat = NTV2_FORMAT_UNKNOWN;
  NTV2FrameRate frameRate = NTV2_FRAMERATE_UNKNOWN;
  NTV2PixelFormat pixelFormat = NTV2_FBF_INVALID;
  NTV2AudioSystem audioSystem = NTV2_AUDIOSYSTEM_INVALID;
  bool acquired = false;

  int width = 0;
  int height = 0;
  int deviceStride = 0;
  int audioChannels = 0;
  std::string modeName;

  std::unique_ptr<PhGpuTexture> surface;
  PhOutputSender sender;
  std::jthread outputThread;
  std::atomic_bool outputting{false};
  std::atomic<uint64_t> transferred{0};
  std::atomic<uint64_t> failures{0};

  std::vector<uint8_t> black;
  std::vector<uint8_t> yuv;

  std::mutex audioMutex;
  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<int32_t> audioSamples;

  bool ensureSurface(PhGpuDevice &device) {
    if (surface)
      return true;
    auto texture = device.newTexture();
    texture->setFormat(PhGpuTextureFormat::BGRA8);
    texture->setSize(static_cast<uint32_t>(width),
                     static_cast<uint32_t>(height));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    return true;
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

      int frameWidth = 0;
      int frameHeight = 0;
      const uint8_t *pixels = sender.takeLatest(frameWidth, frameHeight);
      if (!pixels || frameWidth != width || frameHeight != height)
        pixels = black.data();

      AUTOCIRCULATE_TRANSFER transfer;
      if (pixelFormat == NTV2_FBF_ARGB) {
        transfer.SetVideoBuffer(
            reinterpret_cast<ULWord *>(const_cast<uint8_t *>(pixels)),
            static_cast<ULWord>(static_cast<size_t>(width) * height * 4));
      } else {
        if (libyuv::ARGBToUYVY(pixels, width * 4, yuv.data(), deviceStride,
                               width, height) != 0) {
          failures.fetch_add(1, std::memory_order_relaxed);
          continue;
        }
        transfer.SetVideoBuffer(reinterpret_cast<ULWord *>(yuv.data()),
                                static_cast<ULWord>(yuv.size()));
      }
      addAudio(transfer);

      if (card.AutoCirculateTransfer(channel, transfer)) {
        transferred.fetch_add(1, std::memory_order_relaxed);
        if (preroll < kFrameQueueDepth) {
          ++preroll;
          if (preroll == kFrameQueueDepth && !card.AutoCirculateStart(channel))
            failures.fetch_add(1, std::memory_order_relaxed);
        }
      } else {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
    }
    card.AutoCirculateStop(channel);
  }
};

PhAjaOutputTarget::PhAjaOutputTarget(const std::string &deviceReference,
                                     int channel, int width, int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->requestedReference = deviceReference;
  _impl->channelIndex =
      std::clamp(channel, 0, static_cast<int>(NTV2_MAX_NUM_CHANNELS) - 1);
  _impl->signalWidth = width;
  _impl->signalHeight = height;
}

PhAjaOutputTarget::~PhAjaOutputTarget() { close(); }

PhOutputTargetCaps PhAjaOutputTarget::caps() const {
  PhOutputTargetCaps result;
  result.acceptsAudio = true;
  result.providesClock = true;
  return result;
}

bool PhAjaOutputTarget::open() {
  if (_impl->outputting.load(std::memory_order_acquire))
    return true;
  if (!phAjaOpen(_impl->requestedReference, _impl->card,
                 &_impl->resolvedReference)) {
    PH_LOG_ERROR("PhantomAJANTV2: no output device{}",
                 _impl->requestedReference.empty()
                     ? std::string()
                     : " matching '" + _impl->requestedReference + "'");
    return false;
  }
  if (!_impl->card.features().CanDoPlayback() ||
      _impl->channelIndex >=
          static_cast<int>(_impl->card.features().GetNumVideoOutputs())) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no output channel {}",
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
  if (_impl->card.features().CanDoMultiFormat())
    _impl->card.SetMultiFormatMode(true);
  if (_impl->card.features().HasBiDirectionalSDI()) {
    _impl->card.SetSDITransmitEnable(_impl->channel, true);
    _impl->card.WaitForOutputVerticalInterrupt(NTV2_CHANNEL1, 10);
  }

  const int requestedWidth = _impl->signalWidth > 0 ? _impl->signalWidth : 1920;
  const int requestedHeight =
      _impl->signalHeight > 0 ? _impl->signalHeight : 1080;
  _impl->videoFormat =
      phAjaChooseVideoFormat(_impl->card, requestedWidth, requestedHeight);
  if (!NTV2_IS_VALID_VIDEO_FORMAT(_impl->videoFormat)) {
    PH_LOG_ERROR("PhantomAJANTV2: '{}' has no {}x{} output format",
                 _impl->resolvedReference, requestedWidth, requestedHeight);
    close();
    return false;
  }
  _impl->frameRate = GetNTV2FrameRateFromVideoFormat(_impl->videoFormat);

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
  _impl->deviceStride = static_cast<int>(descriptor.GetBytesPerRow());
  _impl->modeName = NTV2VideoFormatToString(_impl->videoFormat, true);

  _impl->card.DisableChannel(_impl->channel);
  _impl->card.SetVANCMode(NTV2_VANCMODE_OFF, _impl->channel);
  _impl->card.SetVideoFormat(_impl->videoFormat, false, false, _impl->channel);
  _impl->card.SetFrameBufferFormat(_impl->channel, _impl->pixelFormat);
  _impl->card.SetReference(NTV2_REFERENCE_FREERUN);
  _impl->card.SetSDIOutputStandard(
      _impl->channel, GetNTV2StandardFromVideoFormat(_impl->videoFormat));
  if (_impl->pixelFormat == NTV2_FBF_ARGB) {
    _impl->card.Connect(
        GetCSCInputXptFromChannel(_impl->channel),
        GetFrameStoreOutputXptFromChannel(_impl->channel, true));
    _impl->card.Connect(
        GetSDIOutputInputXpt(_impl->channel),
        GetCSCOutputXptFromChannel(_impl->channel, false, false));
  } else {
    _impl->card.Connect(GetSDIOutputInputXpt(_impl->channel),
                        GetFrameStoreOutputXptFromChannel(_impl->channel));
  }
  _impl->card.EnableChannel(_impl->channel);
  _impl->card.SubscribeOutputVerticalEvent(_impl->channel);

  _impl->audioSystem = outputAudioSystemFor(_impl->card, _impl->channel);
  if (NTV2_IS_VALID_AUDIO_SYSTEM(_impl->audioSystem)) {
    int engineChannels = 2;
    if (auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>())
      engineChannels = std::max(2, audio->channels());
    _impl->audioChannels = std::min(
        engineChannels,
        static_cast<int>(_impl->card.features().GetMaxAudioChannels()));
    _impl->card.SetNumberAudioChannels(
        static_cast<ULWord>(_impl->audioChannels), _impl->audioSystem);
    _impl->card.SetAudioRate(NTV2_AUDIO_48K, _impl->audioSystem);
    _impl->card.SetAudioBufferSize(NTV2_AUDIO_BUFFER_BIG, _impl->audioSystem);
    _impl->card.SetSDIOutputAudioSystem(_impl->channel, _impl->audioSystem);
    _impl->card.SetSDIOutputDS2AudioSystem(_impl->channel, _impl->audioSystem);
    _impl->card.SetAudioLoopBack(NTV2_AUDIO_LOOPBACK_OFF, _impl->audioSystem);
  }

  _impl->black.assign(static_cast<size_t>(_impl->width) * _impl->height * 4, 0);
  for (size_t i = 3; i < _impl->black.size(); i += 4)
    _impl->black[i] = 255;
  if (_impl->pixelFormat == NTV2_FBF_8BIT_YCBCR)
    _impl->yuv.resize(descriptor.GetTotalBytes());

  _impl->card.AutoCirculateStop(_impl->channel);
  if (!_impl->card.AutoCirculateInitForOutput(_impl->channel, kFrameQueueDepth,
                                              _impl->audioSystem, 0)) {
    PH_LOG_ERROR("PhantomAJANTV2: could not initialize '{}' output {}",
                 _impl->resolvedReference, _impl->channelIndex + 1);
    close();
    return false;
  }

  _impl->outputting.store(true, std::memory_order_release);
  _impl->outputThread =
      std::jthread([impl = _impl.get()](std::stop_token stop) {
        impl->run(std::move(stop));
      });
  PH_LOG_INFO("PhantomAJANTV2: sending on '{}' output {} ({}, {})",
              _impl->resolvedReference, _impl->channelIndex + 1,
              _impl->modeName,
              _impl->pixelFormat == NTV2_FBF_ARGB ? "BGRA" : "UYVY");
  return true;
}

void PhAjaOutputTarget::close() {
  if (!_impl)
    return;
  _impl->outputting.store(false, std::memory_order_release);
  if (_impl->outputThread.joinable()) {
    _impl->outputThread.request_stop();
    _impl->outputThread.join();
  }
  if (_impl->card.IsOpen()) {
    if (_impl->acquired) {
      _impl->card.AutoCirculateStop(_impl->channel);
      _impl->card.UnsubscribeOutputVerticalEvent(_impl->channel);
      _impl->card.DisableChannel(_impl->channel);
      phAjaRelease(_impl->card);
    }
    _impl->card.Close();
  }
  _impl->acquired = false;
  {
    std::lock_guard lock(_impl->audioMutex);
    _impl->tap = nullptr;
  }
}

void PhAjaOutputTarget::present(PhLayerCompositor &compositor,
                                const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->outputting.load(std::memory_order_acquire))
    return;
  auto *gpuServer = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gpuServer || !gpuServer->getDevice() ||
      !_impl->ensureSurface(*gpuServer->getDevice()))
    return;

  _impl->sender.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });
  if (!_impl->surface->canDownloadBorrowed())
    return;

  auto commandBuffer = gpuServer->getDevice()->acquireCommandBuffer();
  if (!commandBuffer || !commandBuffer->isValid() ||
      !compositor.render(*commandBuffer, *_impl->surface, layers))
    return;
  const auto frame = _impl->surface->downloadBorrowed(*commandBuffer);
  if (frame.isValid())
    _impl->sender.submit(frame.pixels, _impl->width, _impl->height, frame.slot);
}

void PhAjaOutputTarget::setAudioTap(PhAudioTap *tap) {
  std::lock_guard lock(_impl->audioMutex);
  _impl->tap = tap;
}

std::string PhAjaOutputTarget::describe() const {
  if (_impl->resolvedReference.empty())
    return "AJA NTV2";
  std::string result = "AJA \"" + _impl->resolvedReference + "\" output " +
                       std::to_string(_impl->channelIndex + 1);
  if (!_impl->modeName.empty())
    result += " — " + _impl->modeName;
  return result;
}

uint64_t PhAjaOutputTarget::framesTransferred() const {
  return _impl->transferred.load(std::memory_order_relaxed);
}

uint64_t PhAjaOutputTarget::transferFailures() const {
  return _impl->failures.load(std::memory_order_relaxed);
}

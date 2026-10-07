#include "PhMicrophoneResource.hpp"
#include "PhAudioBuffer.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <mutex>
#include <vector>

struct PhMicrophoneResource::Impl : public PhAudioCallback {
  std::unique_ptr<PhAudioDevice> device;
  PhAudioFormat format;

  std::mutex tapMutex;
  std::vector<float> tap; // interleaved, drained by the graph thread
  int tapChannels = 0;    // the width of what is in `tap`

  // Audio thread. Append captured samples, capped at ~0.5s so a stalled graph
  // consumer drops the oldest audio instead of growing unbounded.
  void processAudio(const float *input, float * /*output*/, int frames,
                    int channels) override {
    if (!input || frames <= 0 || channels <= 0)
      return;
    const size_t samples = static_cast<size_t>(frames) * channels;

    std::lock_guard lock(tapMutex);
    // The width is the device's to say, block by block: it is known here
    // before onEnable() has the device back to ask.
    if (tapChannels != channels) {
      tap.clear();
      tapChannels = channels;
    }
    const size_t cap = static_cast<size_t>(format.sampleRate / 2) * channels;
    tap.insert(tap.end(), input, input + samples);
    if (tap.size() > cap)
      tap.erase(tap.begin(), tap.begin() + (tap.size() - cap));
  }
};

PhMicrophoneResource::PhMicrophoneResource()
    : _impl(std::make_unique<Impl>()) {}

PhMicrophoneResource::~PhMicrophoneResource() { onDisable(); }

void PhMicrophoneResource::onEnable() {
  if (_impl->device)
    return;

  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server)
    return;

  PhAudioDeviceDesc desc;
  desc.direction = PhAudioDirection::Capture;
  desc.format = server->format();
  desc.callback = _impl.get();

  _impl->format = desc.format;
  _impl->device = server->openDevice(desc);
  if (!_impl->device) {
    PH_LOG_WARN("PhMicrophoneResource: no recording device");
    return;
  }
  _impl->format = _impl->device->format();
}

void PhMicrophoneResource::onDisable() {
  // Stops the callback before the tap it writes to is cleared.
  _impl->device.reset();
  std::lock_guard lock(_impl->tapMutex);
  _impl->tap.clear();
  _impl->tapChannels = 0;
}

bool PhMicrophoneResource::isCapturing() const {
  return _impl->device != nullptr;
}

std::shared_ptr<PhAudioBuffer> PhMicrophoneResource::acquireAudioBuffer() {
  std::vector<float> samples;
  int channels = 0;
  {
    std::lock_guard lock(_impl->tapMutex);
    if (_impl->tap.empty())
      return nullptr;
    samples = std::move(_impl->tap);
    _impl->tap.clear();
    channels = _impl->tapChannels;
  }
  return std::make_shared<PhAudioBuffer>(std::move(samples), channels,
                                         _impl->format.sampleRate);
}

PH_REGISTRATION {
  PhType<PhMicrophoneResource>("MicrophoneResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .readonly_property("isCapturing", &PhMicrophoneResource::isCapturing);
}

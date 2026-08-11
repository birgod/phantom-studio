#include "PhMicrophoneResource.hpp"
#include "PhAudioBuffer.hpp"
#include "PhEngine.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSoundServer.hpp"
#include <mutex>
#include <vector>

struct PhMicrophoneResource::Impl : public PhSoundCallback {
  std::unique_ptr<PhSoundDevice> device;
  PhSoundFormat format;

  std::mutex tapMutex;
  std::vector<float> tap; // interleaved, drained by the graph thread

  // Audio thread. Append captured samples, capped at ~0.5s so a stalled graph
  // consumer drops the oldest audio instead of growing unbounded.
  void processAudio(const float *input, float * /*output*/,
                    int frames) override {
    if (!input || frames <= 0)
      return;
    const size_t samples = static_cast<size_t>(frames) * format.channels;

    std::lock_guard lock(tapMutex);
    const size_t cap =
        static_cast<size_t>(format.sampleRate / 2) * format.channels;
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

  auto *server = PhEngine::getInstance().getSubsystem<PhSoundServer>();
  if (!server)
    return;

  PhSoundDeviceDesc desc;
  desc.direction = PhSoundDirection::Capture;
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
}

bool PhMicrophoneResource::isCapturing() const {
  return _impl->device != nullptr;
}

std::shared_ptr<PhAudioBuffer> PhMicrophoneResource::acquireAudioBuffer() {
  std::vector<float> samples;
  {
    std::lock_guard lock(_impl->tapMutex);
    if (_impl->tap.empty())
      return nullptr;
    samples = std::move(_impl->tap);
    _impl->tap.clear();
  }
  return std::make_shared<PhAudioBuffer>(
      std::move(samples), _impl->format.channels, _impl->format.sampleRate);
}

PH_REGISTRATION {
  PhType<PhMicrophoneResource>("MicrophoneResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .readonly_property("isCapturing", &PhMicrophoneResource::isCapturing);
}

#include "PhMicrophoneResource.hpp"
#include "PhAudioBuffer.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSoundServer.hpp"
#include <SDL3/SDL.h>
#include <mutex>
#include <vector>

struct PhMicrophoneResource::Impl {
  SDL_AudioStream *stream = nullptr;

  std::mutex tapMutex;
  std::vector<float> tap; // interleaved, drained by the graph thread
};

PhMicrophoneResource::PhMicrophoneResource()
    : _impl(std::make_unique<Impl>()) {}

PhMicrophoneResource::~PhMicrophoneResource() { onDisable(); }

void PhMicrophoneResource::captureCallback(void *userdata,
                                           SDL_AudioStream *stream,
                                           int additionalAmount,
                                           int /*totalAmount*/) {
  if (additionalAmount <= 0)
    return;
  auto *impl = static_cast<PhMicrophoneResource::Impl *>(userdata);

  // Read all newly captured bytes and append to the tap, capped at ~0.5s so a
  // stalled graph consumer drops the oldest audio instead of growing unbounded.
  std::vector<float> chunk(static_cast<size_t>(additionalAmount) /
                           sizeof(float));
  const int got =
      SDL_GetAudioStreamData(stream, chunk.data(), additionalAmount);
  if (got <= 0)
    return;
  const size_t samples = static_cast<size_t>(got) / sizeof(float);

  std::lock_guard lock(impl->tapMutex);
  const size_t cap = static_cast<size_t>(PhSoundServer::kSampleRate / 2) *
                     PhSoundServer::kChannels;
  impl->tap.insert(impl->tap.end(), chunk.begin(), chunk.begin() + samples);
  if (impl->tap.size() > cap)
    impl->tap.erase(impl->tap.begin(),
                    impl->tap.begin() + (impl->tap.size() - cap));
}

void PhMicrophoneResource::onEnable() {
  if (_impl->stream)
    return;

  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_F32;
  spec.channels = PhSoundServer::kChannels;
  spec.freq = PhSoundServer::kSampleRate;

  _impl->stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec,
      &PhMicrophoneResource::captureCallback, _impl.get());
  if (!_impl->stream) {
    PH_LOG_WARN("PhMicrophoneResource: no recording device: {}",
                SDL_GetError());
    return;
  }
  SDL_ResumeAudioStreamDevice(_impl->stream);
  PH_LOG_INFO("PhMicrophoneResource: capturing {}Hz {}ch",
              PhSoundServer::kSampleRate, PhSoundServer::kChannels);
}

void PhMicrophoneResource::onDisable() {
  if (_impl->stream) {
    SDL_DestroyAudioStream(_impl->stream);
    _impl->stream = nullptr;
  }
  std::lock_guard lock(_impl->tapMutex);
  _impl->tap.clear();
}

bool PhMicrophoneResource::isCapturing() const {
  return _impl->stream != nullptr;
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
      std::move(samples), PhSoundServer::kChannels, PhSoundServer::kSampleRate);
}

PH_REGISTRATION {
  PhType<PhMicrophoneResource>("PhMicrophoneResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .readonly_property("isCapturing", &PhMicrophoneResource::isCapturing);
}

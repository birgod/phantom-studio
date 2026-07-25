#include "PhSoundServer.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSoundSource.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

struct PhSoundServer::Impl {
  SDL_AudioStream *stream = nullptr;

  std::mutex sourcesMutex;
  std::vector<PhSoundSource *> sources;                 // caller-owned
  std::vector<std::shared_ptr<PhSoundSource>> oneShots; // server-owned

  // Scratch buffers reused by the callback (audio thread only).
  std::vector<float> mix;
  std::vector<float> scratch;

  void accumulate(PhSoundSource *src, int frames, int channels) {
    std::fill(scratch.begin(), scratch.end(), 0.0f);
    int produced = src->read(scratch.data(), frames, channels);
    const float gain = src->gain();
    const int validSamples = std::clamp(produced, 0, frames) * channels;
    for (int i = 0; i < validSamples; ++i)
      mix[i] += scratch[i] * gain;
  }

  void mixInto(int frames) {
    const int channels = PhSoundServer::kChannels;
    const int samples = frames * channels;
    mix.assign(samples, 0.0f);
    scratch.resize(samples);

    std::lock_guard lock(sourcesMutex);
    for (auto it = sources.begin(); it != sources.end();) {
      accumulate(*it, frames, channels);
      if ((*it)->isFinished())
        it = sources.erase(it);
      else
        ++it;
    }
    for (auto it = oneShots.begin(); it != oneShots.end();) {
      accumulate(it->get(), frames, channels);
      if ((*it)->isFinished())
        it = oneShots.erase(it);
      else
        ++it;
    }

    for (float &v : mix)
      v = std::clamp(v, -1.0f, 1.0f);
  }
};

void PhSoundServer::audioCallback(void *userdata, SDL_AudioStream *stream,
                                  int additionalAmount, int /*totalAmount*/) {
  if (additionalAmount <= 0)
    return;

  auto *impl = static_cast<PhSoundServer::Impl *>(userdata);
  const int bytesPerFrame =
      static_cast<int>(sizeof(float)) * PhSoundServer::kChannels;
  int frames = additionalAmount / bytesPerFrame;
  if (frames <= 0)
    return;

  impl->mixInto(frames);
  SDL_PutAudioStreamData(stream, impl->mix.data(), frames * bytesPerFrame);
}

PhSoundServer::PhSoundServer() : _impl(std::make_unique<Impl>()) {}

PhSoundServer::~PhSoundServer() { finalize(); }

bool PhSoundServer::initialize() {
  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_F32;
  spec.channels = kChannels;
  spec.freq = kSampleRate;

  _impl->stream =
      SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                &PhSoundServer::audioCallback, _impl.get());

  if (!_impl->stream) {
    // Headless / no audio device: run in null mode (not a fatal error).
    PH_LOG_WARN("PhSoundServer: no audio device, running silent: {}",
                SDL_GetError());
    return true;
  }

  SDL_ResumeAudioStreamDevice(_impl->stream);
  PH_LOG_INFO("PhSoundServer: opened device {}Hz {}ch", kSampleRate, kChannels);
  return true;
}

void PhSoundServer::finalize() {
  if (_impl->stream) {
    SDL_DestroyAudioStream(_impl->stream);
    _impl->stream = nullptr;
  }
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->sources.clear();
  _impl->oneShots.clear();
}

void PhSoundServer::addSource(PhSoundSource *source) {
  if (!source)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  if (std::find(_impl->sources.begin(), _impl->sources.end(), source) ==
      _impl->sources.end())
    _impl->sources.push_back(source);
}

void PhSoundServer::removeSource(PhSoundSource *source) {
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->sources.erase(
      std::remove(_impl->sources.begin(), _impl->sources.end(), source),
      _impl->sources.end());
}

void PhSoundServer::playOneShot(std::shared_ptr<PhSoundSource> voice) {
  if (!voice)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->oneShots.push_back(std::move(voice));
}

bool PhSoundServer::isDeviceOpen() const { return _impl->stream != nullptr; }

PH_REGISTRATION {
  PhType<PhSoundServer>("PhSoundServer")
      .module("Phantom.Sound")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("isDeviceOpen", &PhSoundServer::isDeviceOpen);
}

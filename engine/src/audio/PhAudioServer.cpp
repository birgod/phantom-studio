#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhLogger.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>

struct PhAudioServer::Impl {
  SDL_AudioStream *stream = nullptr;

  std::mutex sourcesMutex;
  std::vector<PhAudioSource *> sources;                  // caller-owned
  std::vector<std::shared_ptr<PhAudioSource>> oneShots;  // server-owned

  // Scratch buffers reused by the callback (audio thread only).
  std::vector<float> mix;
  std::vector<float> scratch;

  void accumulate(PhAudioSource *src, int frames, int channels) {
    std::fill(scratch.begin(), scratch.end(), 0.0f);
    int produced = src->read(scratch.data(), frames, channels);
    const float gain = src->gain();
    const int validSamples = std::clamp(produced, 0, frames) * channels;
    for (int i = 0; i < validSamples; ++i)
      mix[i] += scratch[i] * gain;
  }

  void mixInto(int frames) {
    const int channels = PhAudioServer::kChannels;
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

void PhAudioServer::audioCallback(void *userdata, SDL_AudioStream *stream,
                                  int additionalAmount, int /*totalAmount*/) {
  if (additionalAmount <= 0)
    return;

  auto *impl = static_cast<PhAudioServer::Impl *>(userdata);
  const int bytesPerFrame =
      static_cast<int>(sizeof(float)) * PhAudioServer::kChannels;
  int frames = additionalAmount / bytesPerFrame;
  if (frames <= 0)
    return;

  impl->mixInto(frames);
  SDL_PutAudioStreamData(stream, impl->mix.data(),
                         frames * bytesPerFrame);
}

PhAudioServer::PhAudioServer() : _impl(std::make_unique<Impl>()) {}

PhAudioServer::~PhAudioServer() { finalize(); }

bool PhAudioServer::initialize() {
  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_F32;
  spec.channels = kChannels;
  spec.freq = kSampleRate;

  _impl->stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &PhAudioServer::audioCallback,
      _impl.get());

  if (!_impl->stream) {
    // Headless / no audio device: run in null mode (not a fatal error).
    PH_LOG_WARN("PhAudioServer: no audio device, running silent: {}",
                SDL_GetError());
    return true;
  }

  SDL_ResumeAudioStreamDevice(_impl->stream);
  PH_LOG_INFO("PhAudioServer: opened device {}Hz {}ch", kSampleRate, kChannels);
  return true;
}

void PhAudioServer::finalize() {
  if (_impl->stream) {
    SDL_DestroyAudioStream(_impl->stream);
    _impl->stream = nullptr;
  }
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->sources.clear();
  _impl->oneShots.clear();
}

void PhAudioServer::addSource(PhAudioSource *source) {
  if (!source)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  if (std::find(_impl->sources.begin(), _impl->sources.end(), source) ==
      _impl->sources.end())
    _impl->sources.push_back(source);
}

void PhAudioServer::removeSource(PhAudioSource *source) {
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->sources.erase(
      std::remove(_impl->sources.begin(), _impl->sources.end(), source),
      _impl->sources.end());
}

void PhAudioServer::playOneShot(std::shared_ptr<PhAudioSource> voice) {
  if (!voice)
    return;
  std::lock_guard lock(_impl->sourcesMutex);
  _impl->oneShots.push_back(std::move(voice));
}

bool PhAudioServer::isDeviceOpen() const { return _impl->stream != nullptr; }

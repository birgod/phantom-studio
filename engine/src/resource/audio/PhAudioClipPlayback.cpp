#include "PhAudioClipPlayback.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhEngine.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {

// A persistent, controllable voice: the device thread reads under atomics; the
// GUI thread drives transport. Never reports finished, so the server keeps it
// until the owning playback unregisters it.
class PhClipVoice : public PhAudioSource {
public:
  PhClipVoice(std::shared_ptr<const std::vector<float>> pcm, int channels)
      : _pcm(std::move(pcm)), _channels(channels) {}

  int read(float *out, int frames, int channels) override {
    if (channels != _channels || _paused.load(std::memory_order_acquire)) {
      return 0; // silence, without advancing
    }
    const size_t total = _pcm->size();
    size_t cursor = _cursor.load(std::memory_order_acquire);
    if (cursor >= total) {
      _paused.store(true, std::memory_order_release); // reached the end
      return 0;
    }
    const size_t want = static_cast<size_t>(frames) * channels;
    const size_t n = std::min(want, total - cursor);
    std::memcpy(out, _pcm->data() + cursor, n * sizeof(float));
    _cursor.store(cursor + n, std::memory_order_release);
    return static_cast<int>(n / channels);
  }

  bool isFinished() const override { return false; }

  void setPaused(bool paused) {
    _paused.store(paused, std::memory_order_release);
  }
  bool paused() const { return _paused.load(std::memory_order_acquire); }
  void setCursor(size_t cursor) {
    _cursor.store(std::min(cursor, _pcm->size()), std::memory_order_release);
  }
  size_t cursor() const { return _cursor.load(std::memory_order_acquire); }
  bool atEnd() const { return cursor() >= _pcm->size(); }

private:
  std::shared_ptr<const std::vector<float>> _pcm;
  int _channels;
  std::atomic<size_t> _cursor{0};
  std::atomic<bool> _paused{true};
};

} // namespace

struct PhAudioClipPlayback::Impl {
  std::shared_ptr<PhClipVoice> voice;
  PhAudioServer *server = nullptr;
  int channels = 0;
  int sampleRate = 0;
  size_t frameStride = 0;  // channels, in samples per frame
  size_t totalSamples = 0; // full pcm length

  double toSeconds(size_t cursor) const {
    return sampleRate > 0 && frameStride > 0
               ? static_cast<double>(cursor / frameStride) / sampleRate
               : 0.0;
  }
};

PhAudioClipPlayback::PhAudioClipPlayback(
    std::shared_ptr<const std::vector<float>> pcm, int channels, int sampleRate)
    : _impl(std::make_unique<Impl>()) {
  _impl->channels = channels;
  _impl->sampleRate = sampleRate;
  _impl->frameStride = static_cast<size_t>(std::max(1, channels));
  _impl->totalSamples = pcm ? pcm->size() : 0;
  _impl->voice = std::make_shared<PhClipVoice>(std::move(pcm), channels);
  _impl->server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (_impl->server)
    _impl->server->addSource(_impl->voice.get());
}

PhAudioClipPlayback::~PhAudioClipPlayback() {
  if (_impl->server && _impl->voice)
    _impl->server->removeSource(_impl->voice.get());
}

void PhAudioClipPlayback::play() {
  if (_impl->voice->atEnd())
    _impl->voice->setCursor(0);
  _impl->voice->setPaused(false);
}

void PhAudioClipPlayback::pause() { _impl->voice->setPaused(true); }

void PhAudioClipPlayback::stop() {
  _impl->voice->setPaused(true);
  _impl->voice->setCursor(0);
}

void PhAudioClipPlayback::seek(double seconds) {
  const size_t frame =
      static_cast<size_t>(std::max(0.0, seconds) * _impl->sampleRate);
  _impl->voice->setCursor(frame * _impl->frameStride);
}

bool PhAudioClipPlayback::isPlaying() const { return !_impl->voice->paused(); }

double PhAudioClipPlayback::position() const {
  return _impl->toSeconds(_impl->voice->cursor());
}

double PhAudioClipPlayback::duration() const {
  return _impl->toSeconds(_impl->totalSamples);
}

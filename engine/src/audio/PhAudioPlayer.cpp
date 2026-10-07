#include "PhAudioPlayer.hpp"
#include "PhAudioClip.hpp"
#include "PhAudioClipResource.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhEngine.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <atomic>
#include <vector>

namespace {

// A persistent, controllable voice: the device thread reads under atomics; the
// owning thread drives transport. Never reports finished, so the server keeps
// it until the player unregisters it. Reads at a fractional rate (nearest
// sample) so playback speed is adjustable, and wraps at the end when looping.
class PhClipVoice : public PhAudioSource {
public:
  PhClipVoice(std::shared_ptr<const std::vector<float>> pcm, int channels)
      : _pcm(std::move(pcm)), _channels(channels) {
    _totalFrames = _channels > 0 ? _pcm->size() / _channels : 0;
  }

  int read(float *out, int frames, int channels) override {
    if (_paused.load(std::memory_order_acquire) || _totalFrames == 0)
      return 0;
    double phase = _phase.load(std::memory_order_acquire);
    const double rate = _rate.load(std::memory_order_acquire);
    const bool loop = _loop.load(std::memory_order_acquire);
    int produced = 0;
    for (int f = 0; f < frames; ++f) {
      if (phase >= static_cast<double>(_totalFrames)) {
        if (loop)
          phase -= static_cast<double>(_totalFrames);
        else
          break;
      }
      const size_t fi = static_cast<size_t>(phase);
      phMapAudioChannels(_pcm->data() + fi * _channels, _channels,
                         out + static_cast<size_t>(f) * channels, channels, 1);
      phase += rate;
      ++produced;
    }
    _phase.store(phase, std::memory_order_release);
    if (produced < frames && !loop)
      _paused.store(true, std::memory_order_release); // reached the end
    return produced;
  }

  bool isFinished() const override { return false; }

  void setPaused(bool paused) {
    _paused.store(paused, std::memory_order_release);
  }
  bool paused() const { return _paused.load(std::memory_order_acquire); }
  void setFrame(double frame) {
    _phase.store(std::clamp(frame, 0.0, static_cast<double>(_totalFrames)),
                 std::memory_order_release);
  }
  double frame() const { return _phase.load(std::memory_order_acquire); }
  bool atEnd() const { return frame() >= static_cast<double>(_totalFrames); }
  size_t totalFrames() const { return _totalFrames; }
  void setRate(double rate) { _rate.store(rate, std::memory_order_release); }
  void setLoop(bool loop) { _loop.store(loop, std::memory_order_release); }

private:
  std::shared_ptr<const std::vector<float>> _pcm;
  int _channels;
  size_t _totalFrames = 0;
  std::atomic<double> _phase{0.0}; // playhead, in frames
  std::atomic<double> _rate{1.0};
  std::atomic<bool> _loop{false};
  std::atomic<bool> _paused{true};
};

} // namespace

struct PhAudioPlayer::Impl {
  PhResourceRef<PhAudioClipResource> clip;
  bool active = false;
  bool autoPlay = false;
  bool loop = false;
  bool mute = false;
  float volume = 1.0f;
  double rate = 1.0;

  std::shared_ptr<PhClipVoice> voice;
  PhAudioServer *server = nullptr;
  int sampleRate = 0;
  bool autoRegister = true;
  std::string bus;

  float effectiveGain() const { return mute ? 0.0f : volume; }

  double toSeconds(double frame) const {
    return sampleRate > 0 ? frame / sampleRate : 0.0;
  }
};

PhAudioPlayer::PhAudioPlayer() : _impl(std::make_unique<Impl>()) {}

PhAudioPlayer::~PhAudioPlayer() { close(); }

void PhAudioPlayer::setClip(PhSharedRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  const bool active = _impl->active;
  if (active)
    close();
  _impl->clip.set(clip.shared());
  if (active)
    open();
}

PhSharedRef<PhAudioClipResource> PhAudioPlayer::getClip() const {
  return _impl->clip.shared();
}

void PhAudioPlayer::open() {
  if (_impl->active)
    return;
  _impl->active = true;
  _impl->clip.setActive(true);

  auto *res = _impl->clip.get();
  if (!res)
    return;
  if (!res->getClip()->isValid())
    res->load();
  const auto &clip = res->getClip();
  if (!clip->isValid())
    return;

  _impl->sampleRate = clip->sampleRate();
  _impl->voice =
      std::make_shared<PhClipVoice>(clip->samples(), clip->channels());
  _impl->voice->setGain(_impl->effectiveGain());
  _impl->voice->setRate(_impl->rate);
  _impl->voice->setLoop(_impl->loop);

  _impl->server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (_impl->server && _impl->autoRegister)
    _impl->server->addSource(_impl->voice.get(), _impl->bus);

  if (_impl->autoPlay)
    play();
}

void PhAudioPlayer::close() {
  if (!_impl->active)
    return;
  if (_impl->server && _impl->autoRegister && _impl->voice)
    _impl->server->removeSource(_impl->voice.get());
  _impl->voice.reset();
  _impl->server = nullptr;
  _impl->clip.setActive(false);
  _impl->active = false;
}

bool PhAudioPlayer::isOpen() const { return _impl->voice != nullptr; }

void PhAudioPlayer::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  // Adding a source again is how it changes bus.
  if (_impl->server && _impl->autoRegister && _impl->voice)
    _impl->server->addSource(_impl->voice.get(), _impl->bus);
}

const std::string &PhAudioPlayer::bus() const { return _impl->bus; }

void PhAudioPlayer::setAutoRegister(bool autoRegister) {
  _impl->autoRegister = autoRegister;
}
bool PhAudioPlayer::autoRegister() const { return _impl->autoRegister; }

PhAudioSource *PhAudioPlayer::voice() const { return _impl->voice.get(); }

void PhAudioPlayer::play() {
  if (!_impl->voice)
    return;
  if (_impl->voice->atEnd())
    _impl->voice->setFrame(0.0);
  _impl->voice->setPaused(false);
}

void PhAudioPlayer::pause() {
  if (_impl->voice)
    _impl->voice->setPaused(true);
}

void PhAudioPlayer::stop() {
  if (_impl->voice) {
    _impl->voice->setPaused(true);
    _impl->voice->setFrame(0.0);
  }
}

void PhAudioPlayer::seek(double seconds) {
  if (_impl->voice)
    _impl->voice->setFrame(std::max(0.0, seconds) * _impl->sampleRate);
}

PhPlaybackState PhAudioPlayer::playbackState() const {
  if (!_impl->voice)
    return PhPlaybackState::Stopped;
  if (!_impl->voice->paused())
    return PhPlaybackState::Playing;
  if (_impl->voice->atEnd())
    return PhPlaybackState::Ended;
  return _impl->voice->frame() > 0.0 ? PhPlaybackState::Paused
                                     : PhPlaybackState::Stopped;
}

double PhAudioPlayer::position() const {
  return _impl->voice ? _impl->toSeconds(_impl->voice->frame()) : 0.0;
}

double PhAudioPlayer::duration() const {
  return _impl->voice ? _impl->toSeconds(
                            static_cast<double>(_impl->voice->totalFrames()))
                      : 0.0;
}

void PhAudioPlayer::setLoop(bool loop) {
  _impl->loop = loop;
  if (_impl->voice)
    _impl->voice->setLoop(loop);
}
bool PhAudioPlayer::loop() const { return _impl->loop; }

void PhAudioPlayer::setRate(double rate) {
  _impl->rate = rate;
  if (_impl->voice)
    _impl->voice->setRate(rate);
}
double PhAudioPlayer::rate() const { return _impl->rate; }

void PhAudioPlayer::setMute(bool mute) {
  _impl->mute = mute;
  if (_impl->voice)
    _impl->voice->setGain(_impl->effectiveGain());
}
bool PhAudioPlayer::mute() const { return _impl->mute; }

void PhAudioPlayer::setVolume(float volume) {
  _impl->volume = volume;
  if (_impl->voice)
    _impl->voice->setGain(_impl->effectiveGain());
}
float PhAudioPlayer::volume() const { return _impl->volume; }

void PhAudioPlayer::setAutoPlay(bool autoPlay) { _impl->autoPlay = autoPlay; }
bool PhAudioPlayer::autoPlay() const { return _impl->autoPlay; }

void PhAudioPlayer::setPlaying(bool playing) {
  if (playing)
    play();
  else
    pause();
}

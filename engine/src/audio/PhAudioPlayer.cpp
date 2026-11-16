#include "audio/PhAudioPlayer.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <vector>

namespace {

// A persistent, controllable voice: the device thread reads under atomics; the
// owning thread drives transport. Never reports finished, so the server keeps
// it until the player unregisters it. Reads at a fractional rate (nearest
// sample) so playback speed is adjustable, and wraps at the end when looping.
//
// A start can wait for a frame of the mix clock (playAt): the block it falls in
// is silent up to that frame, and a start found already passed begins where
// the clip would have been by now -- either way every voice given the frame is
// on the same sample from then on.
class PhClipVoice : public PhAudioSource {
public:
  PhClipVoice(std::shared_ptr<const std::vector<float>> pcm, int channels,
              const PhAudioServer *clock)
      : _pcm(std::move(pcm)), _channels(channels), _clock(clock) {
    _totalFrames = _channels > 0 ? _pcm->size() / _channels : 0;
  }

  int read(float *out, int frames, int channels) override {
    const int lead = takeStart(frames);
    if (lead < 0 || _paused.load(std::memory_order_acquire) ||
        _totalFrames == 0)
      return 0;
    double phase = _phase.load(std::memory_order_acquire);
    const double rate = _rate.load(std::memory_order_acquire);
    const bool loop = _loop.load(std::memory_order_acquire);
    std::fill_n(out, static_cast<size_t>(lead) * channels, 0.0f);
    int f = lead;
    for (; f < frames; ++f) {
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
    }
    _phase.store(phase, std::memory_order_release);
    if (f < frames && !loop)
      _paused.store(true, std::memory_order_release); // reached the end
    return f;
  }

  bool isFinished() const override { return false; }

  void setPaused(bool paused) {
    _startFrame.store(kNoStart, std::memory_order_release);
    _paused.store(paused, std::memory_order_release);
  }
  bool paused() const { return _paused.load(std::memory_order_acquire); }
  // Start at `phase` (frames into the clip) on mix frame `mixFrame`.
  void startAt(int64_t mixFrame, double phase) {
    _paused.store(true, std::memory_order_release);
    _startPhase.store(phase, std::memory_order_release);
    _startFrame.store(mixFrame, std::memory_order_release);
  }
  bool startPending() const {
    return _startFrame.load(std::memory_order_acquire) != kNoStart;
  }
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
  static constexpr int64_t kNoStart = INT64_MIN;

  // Silent frames before a start that falls in this block: 0 when there is
  // none, -1 when it falls after this block.
  int takeStart(int frames) {
    int64_t start = _startFrame.load(std::memory_order_acquire);
    if (start == kNoStart || !_clock)
      return 0;
    const int64_t offset = start - _clock->mixFrame();
    if (offset >= frames)
      return -1;
    // Lost to a pause or a new start meanwhile: that one decides.
    if (!_startFrame.compare_exchange_strong(start, kNoStart,
                                             std::memory_order_acq_rel))
      return 0;
    double phase = _startPhase.load(std::memory_order_acquire);
    if (offset < 0)
      phase += static_cast<double>(-offset) * _rate.load();
    const double total = static_cast<double>(_totalFrames);
    if (phase >= total && _loop.load() && total > 0.0)
      phase = std::fmod(phase, total);
    _phase.store(phase, std::memory_order_release);
    _paused.store(phase >= total, std::memory_order_release);
    return static_cast<int>(std::max<int64_t>(offset, 0));
  }

  std::shared_ptr<const std::vector<float>> _pcm;
  int _channels;
  const PhAudioServer *_clock;
  size_t _totalFrames = 0;
  std::atomic<double> _phase{0.0}; // playhead, in frames
  std::atomic<double> _rate{1.0};
  std::atomic<bool> _loop{false};
  std::atomic<bool> _paused{true};
  std::atomic<int64_t> _startFrame{kNoStart}; // on the mix clock
  std::atomic<double> _startPhase{0.0};
};

} // namespace

struct PhAudioPlayer::Impl {
  PhResourceClaim<PhAudioClipResource> clip;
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

void PhAudioPlayer::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  const bool active = _impl->active;
  if (active)
    close();
  _impl->clip.set(clip.shared());
  if (active)
    open();
}

PhRef<PhAudioClipResource> PhAudioPlayer::getClip() const {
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
  _impl->server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  _impl->voice = std::make_shared<PhClipVoice>(clip->samples(),
                                               clip->channels(), _impl->server);
  _impl->voice->setGain(_impl->effectiveGain());
  _impl->voice->setRate(_impl->rate);
  _impl->voice->setLoop(_impl->loop);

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

void PhAudioPlayer::playAt(double mixTime, double position) {
  if (!_impl->voice)
    return;
  // Without a mixer there is no clock to wait for.
  if (!_impl->server) {
    seek(position);
    play();
    return;
  }
  // The mix clock counts at the mixer's rate, the clip at its own.
  _impl->voice->startAt(std::llround(mixTime * _impl->server->sampleRate()),
                        std::max(0.0, position) * _impl->sampleRate);
}

PhPlaybackState PhAudioPlayer::playbackState() const {
  if (!_impl->voice)
    return PhPlaybackState::Stopped;
  if (!_impl->voice->paused() || _impl->voice->startPending())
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

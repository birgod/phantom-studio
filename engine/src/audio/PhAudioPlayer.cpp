#include "audio/PhAudioPlayer.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "core/PhLease.hpp"
#include "core/PhSignal.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <mutex>
#include <vector>

namespace {

// A persistent, controllable voice: the device thread reads under atomics; the
// owning thread drives transport. Never reports finished, so the server keeps
// it until the player unregisters it. Reads at a fractional rate (nearest
// sample) so playback speed is adjustable, and wraps at the end when looping.
//
// A start can wait for a frame of the mix clock (playAt): the block it falls in
// has what played before up to that frame, and a start found already passed
// begins where the clip would have been by now -- either way every voice given
// the frame is on the same sample from then on.
//
// The clip can be replaced while it plays (a reload, a clip still decoding when
// the player opened): the playhead stays, and a start waits for samples to
// start on.
class PhClipVoice : public PhAudioSource {
public:
  explicit PhClipVoice(const PhAudioServer *clock) : _clock(clock) {}

  // ⚠️ Takes the lock the device thread reads under, so the clip it lets go is
  // freed here, never on the device thread.
  void setClip(std::shared_ptr<const PhAudioClip> clip) {
    {
      std::lock_guard lock(_clipMutex);
      if (clip == _clip)
        return;
      _clip.swap(clip);
      const size_t total = _clip && _clip->isValid()
                               ? static_cast<size_t>(_clip->frameCount())
                               : 0;
      _totalFrames.store(total, std::memory_order_release);
      _sampleRate.store(_clip ? _clip->sampleRate() : 0,
                        std::memory_order_release);
      if (_phase.load(std::memory_order_acquire) > static_cast<double>(total))
        _phase.store(static_cast<double>(total), std::memory_order_release);
    }
  }

  int read(float *out, int frames, int channels) override {
    std::lock_guard lock(_clipMutex);
    const size_t totalFrames = _totalFrames.load(std::memory_order_acquire);
    // No samples yet: a start waits for them rather than passing unheard.
    if (totalFrames == 0)
      return 0;
    // A pause and a start in one block: what plays gives way first.
    const int until = takePause(frames);
    const int from = takeStart(frames);
    const int end = std::min(until, from);
    int heard = 0;
    int fadeFrom = 0; // one that is not over yet goes on
    if (!_paused.load(std::memory_order_acquire)) {
      heard = play(out, 0, end, channels);
      if (heard == end && end < frames) {
        cut();
        fadeFrom = end;
      }
      if (until < frames)
        _paused.store(true, std::memory_order_release);
    }
    if (from < frames) {
      std::fill(out + static_cast<size_t>(heard) * channels,
                out + static_cast<size_t>(from) * channels, 0.0f);
      if (begin())
        heard = from + play(out, from, frames, channels);
    }
    return fade(out, fadeFrom, heard, frames, channels);
  }

  bool isFinished() const override { return false; }

  void setPaused(bool paused) {
    _startFrame.store(kNone, std::memory_order_release);
    _pauseFrame.store(kNone, std::memory_order_release);
    _paused.store(paused, std::memory_order_release);
  }
  bool paused() const { return _paused.load(std::memory_order_acquire); }
  // Start at `phase` (frames into the clip) on mix frame `mixFrame`. What plays
  // goes on until then.
  void startAt(int64_t mixFrame, double phase) {
    _pauseFrame.store(kNone, std::memory_order_release);
    _startPhase.store(phase, std::memory_order_release);
    _startFrame.store(mixFrame, std::memory_order_release);
  }
  // Paused from mix frame `mixFrame` on.
  void pauseAt(int64_t mixFrame) {
    _pauseFrame.store(mixFrame, std::memory_order_release);
  }
  // Frames further along, from the next block on.
  void nudge(double frames) {
    _nudged.fetch_add(frames, std::memory_order_acq_rel);
  }
  bool startPending() const {
    return _startFrame.load(std::memory_order_acquire) != kNone;
  }
  // Before the samples arrive the frame is kept as asked; setClip brings it
  // within the clip.
  void setFrame(double frame) {
    const size_t total = totalFrames();
    frame = std::max(frame, 0.0);
    if (total > 0)
      frame = std::min(frame, static_cast<double>(total));
    _phase.store(frame, std::memory_order_release);
  }
  double frame() const { return _phase.load(std::memory_order_acquire); }
  // With no samples yet nothing has ended.
  bool atEnd() const {
    const size_t total = totalFrames();
    return total > 0 && frame() >= static_cast<double>(total);
  }
  size_t totalFrames() const {
    return _totalFrames.load(std::memory_order_acquire);
  }
  int sampleRate() const { return _sampleRate.load(std::memory_order_acquire); }
  void setRate(double rate) { _rate.store(rate, std::memory_order_release); }
  void setLoop(bool loop) { _loop.store(loop, std::memory_order_release); }

private:
  static constexpr int64_t kNone = INT64_MIN;
  static constexpr int kMaxChannels = 64;

  // --- The device thread's -------------------------------------------------

  // The frame of this block that `at` falls on; `frames` when there is none, or
  // it is still to come. Taken, it is over with.
  int take(std::atomic<int64_t> &at, int frames, int64_t &late) {
    int64_t frame = at.load(std::memory_order_acquire);
    if (frame == kNone || !_clock)
      return frames;
    const int64_t offset = frame - _clock->mixFrame();
    // Lost to another command meanwhile: that one decides.
    if (offset >= frames ||
        !at.compare_exchange_strong(frame, kNone, std::memory_order_acq_rel))
      return frames;
    late = std::max<int64_t>(-offset, 0);
    return static_cast<int>(std::max<int64_t>(offset, 0));
  }
  int takePause(int frames) {
    int64_t late = 0;
    return take(_pauseFrame, frames, late);
  }
  int takeStart(int frames) { return take(_startFrame, frames, _late); }

  // Puts the playhead where the start that was taken is. False when the clip is
  // over by now.
  bool begin() {
    // Told too late, it begins where it would have been.
    double phase = _startPhase.load(std::memory_order_acquire) +
                   static_cast<double>(_late) * _rate.load();
    const double total = static_cast<double>(totalFrames());
    if (phase >= total && _loop.load() && total > 0.0)
      phase = std::fmod(phase, total);
    _phase.store(phase, std::memory_order_release);
    _paused.store(phase >= total, std::memory_order_release);
    return phase < total;
  }

  // Frames [from, to) of the block, from the playhead on; how many there were.
  int play(float *out, int from, int to, int channels) {
    const double total = static_cast<double>(totalFrames());
    const float *pcm = _clip->samples()->data();
    const int clipChannels = _clip->channels();
    double phase =
        std::max(0.0, _phase.load(std::memory_order_acquire) +
                          _nudged.exchange(0.0, std::memory_order_acq_rel));
    const double rate = _rate.load(std::memory_order_acquire);
    const bool loop = _loop.load(std::memory_order_acquire);
    int f = from;
    for (; f < to; ++f) {
      if (phase >= total) {
        if (!loop)
          break;
        phase -= total;
      }
      const size_t fi = static_cast<size_t>(phase);
      phMapAudioChannels(pcm + fi * clipChannels, clipChannels,
                         out + static_cast<size_t>(f) * channels, channels, 1);
      phase += rate;
    }
    _phase.store(phase, std::memory_order_release);
    if (f > from) {
      const float *last = out + static_cast<size_t>(f - 1) * channels;
      _lastChannels = std::min(channels, kMaxChannels);
      std::copy_n(last, _lastChannels, _last.begin());
    }
    if (f < to)
      _paused.store(true, std::memory_order_release); // reached the end
    return f - from;
  }

  // What plays is broken off: what is left of its last sample goes away within
  // a few milliseconds, which is no click.
  void cut() {
    _tail = _last;
    _tailGain = _lastChannels > 0 ? 1.0f : 0.0f;
  }
  // Lays that over the block from frame `from` on, `heard` frames of which have
  // something in them; how many then have.
  int fade(float *out, int from, int heard, int frames, int channels) {
    if (_tailGain <= 0.0f)
      return heard;
    const float step =
        1.0f / (0.005f * static_cast<float>(std::max(1, _clock->sampleRate())));
    for (int f = from; f < frames && _tailGain > 0.0f; ++f) {
      float *at = out + static_cast<size_t>(f) * channels;
      if (f >= heard) {
        std::fill_n(at, channels, 0.0f);
        heard = f + 1;
      }
      for (int c = 0; c < std::min(channels, _lastChannels); ++c)
        at[c] += _tail[static_cast<size_t>(c)] * _tailGain;
      _tailGain -= step;
    }
    return heard;
  }

  std::array<float, kMaxChannels> _last{};
  std::array<float, kMaxChannels> _tail{};
  int _lastChannels = 0;
  float _tailGain = 0.0f;
  int64_t _late = 0; // frames, of the start that was taken

  std::mutex _clipMutex;
  std::shared_ptr<const PhAudioClip> _clip;
  const PhAudioServer *_clock;
  std::atomic<size_t> _totalFrames{0};
  std::atomic<int> _sampleRate{0};
  std::atomic<double> _phase{0.0}; // playhead, in frames
  std::atomic<double> _nudged{0.0};
  std::atomic<double> _rate{1.0};
  std::atomic<bool> _loop{false};
  std::atomic<bool> _paused{true};
  std::atomic<int64_t> _startFrame{kNone}; // on the mix clock
  std::atomic<int64_t> _pauseFrame{kNone};
  std::atomic<double> _startPhase{0.0};
};

} // namespace

struct PhAudioPlayer::Impl {
  PhRef<PhAudioClipResource> clip;
  PhLease<PhAudioClipResource> use; // while active
  bool active = false;
  bool autoPlay = false;
  bool loop = false;
  bool mute = false;
  float volume = 1.0f;
  double rate = 1.0;

  std::shared_ptr<PhClipVoice> voice;
  PhAudioServer *server = nullptr;
  // The clip resource's changed(), which hands its new clip to the voice.
  PhSignal<PhResourceChangedEvent>::ConnectionId following = 0;
  bool autoRegister = true;
  std::string bus;

  float effectiveGain() const { return mute ? 0.0f : volume; }

  // The clip's rate; before it has arrived, the mixer's, which every clip is
  // decoded at.
  int sampleRate() const {
    if (voice && voice->sampleRate() > 0)
      return voice->sampleRate();
    return server ? server->format().sampleRate : PhAudioFormat{}.sampleRate;
  }
  double toSeconds(double frame) const { return frame / sampleRate(); }
};

PhAudioPlayer::PhAudioPlayer() : _impl(std::make_unique<Impl>()) {}

PhAudioPlayer::~PhAudioPlayer() { close(); }

void PhAudioPlayer::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  const bool active = _impl->active;
  if (active)
    close();
  _impl->clip = clip;
  if (active)
    open();
}

PhRef<PhAudioClipResource> PhAudioPlayer::clip() const { return _impl->clip; }

void PhAudioPlayer::open() {
  if (_impl->active)
    return;
  // Has it loaded, on a loading thread when it has a file to decode: the voice
  // takes the clip when it is there, and plays from then.
  _impl->use = PhLease(_impl->clip.shared());
  _impl->active = true;

  const std::shared_ptr<PhAudioClipResource> res = _impl->clip.shared();
  if (!res)
    return;

  _impl->server = PhEngine::instance().findSubsystem<PhAudioServer>();
  _impl->voice = std::make_shared<PhClipVoice>(_impl->server);
  _impl->voice->setGain(_impl->effectiveGain());
  _impl->voice->setRate(_impl->rate);
  _impl->voice->setLoop(_impl->loop);
  // Told on a loading thread. ⚠️ A disconnect does not wait for a call under
  // way, so the call holds what it touches, never the player.
  _impl->following = res->changed().connect(
      [voice = _impl->voice, res](const PhResourceChangedEvent &) {
        voice->setClip(res->clip());
      });
  _impl->voice->setClip(res->clip());

  if (_impl->server && _impl->autoRegister)
    _impl->server->addSource(_impl->voice.get(), _impl->bus);

  if (_impl->autoPlay)
    play();
}

void PhAudioPlayer::close() {
  if (!_impl->active)
    return;
  if (auto res = _impl->clip.shared(); res && _impl->following)
    res->changed().disconnect(_impl->following);
  _impl->following = 0;
  if (_impl->server && _impl->autoRegister && _impl->voice)
    _impl->server->removeSource(_impl->voice.get());
  _impl->voice.reset();
  _impl->server = nullptr;
  _impl->use.reset();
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
    _impl->voice->setFrame(std::max(0.0, seconds) * _impl->sampleRate());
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
                        std::max(0.0, position) * _impl->sampleRate());
}

bool PhAudioPlayer::pauseAt(double mixTime) {
  if (!_impl->voice || !_impl->server ||
      playbackState() != PhPlaybackState::Playing)
    return false;
  _impl->voice->pauseAt(std::llround(mixTime * _impl->server->sampleRate()));
  return true;
}

void PhAudioPlayer::nudge(double seconds) {
  if (_impl->voice && !_impl->voice->paused())
    _impl->voice->nudge(seconds * _impl->sampleRate());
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

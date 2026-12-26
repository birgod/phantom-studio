#include "audio/PhAudioPlayer.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "audio/dsp/PhAudioEvents.hpp"
#include "audio/dsp/PhAudioSpeed.hpp"
#include "core/PhLease.hpp"
#include "core/PhSignal.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <mutex>
#include <utility>
#include <vector>

namespace {

// A persistent, controllable voice: the device thread reads under atomics; the
// owning thread drives transport. Never reports finished, so the server keeps
// it until the player unregisters it. As fast as it was recorded it gives the
// samples there are; at another speed, or that of the music, it reads between
// them (PhAudioSpeed). When looping it wraps at the end of what is looped.
//
// A start can wait for a frame of the mix clock (playAt): the block it falls in
// has what played before up to that frame, and a start found already passed
// begins where the clip would have been by now -- either way every voice given
// the frame is on the same sample from then on.
//
// The clip can be replaced while it plays (a reload, a clip still decoding when
// the player opened): the playhead stays, and a start waits for samples to
// start on.
//
// ⚠️ Commands come while a block is being read, and both sides write whether it
// is paused and where the playhead is. What the device thread writes holds only
// while no command came since what it goes by, which each of the two is counted
// for: a pause must not be undone by the start it was to prevent.
class PhClipVoice : public PhAudioSource {
public:
  explicit PhClipVoice(const PhAudioServer *clock) : _clock(clock) {}

  // ⚠️ Takes the lock the device thread reads under, so the clip it lets go is
  // freed here, never on the device thread.
  void setClip(std::shared_ptr<const PhAudioClip> clip) {
    // Made here for the same reason.
    PhAudioSpeed speed;
    std::vector<float> scratch;
    if (clip && clip->isValid()) {
      speed.prepare(clip->channels());
      scratch.resize(static_cast<size_t>(kRun) * clip->channels());
    }
    {
      std::lock_guard lock(_clipMutex);
      if (clip == _clip)
        return;
      _clip.swap(clip);
      std::swap(_speed, speed);
      _scratch.swap(scratch);
      _isVaried = false;
      const size_t total = _clip && _clip->isValid()
                               ? static_cast<size_t>(_clip->frameCount())
                               : 0;
      _totalFrames.store(total, std::memory_order_release);
      _sampleRate.store(_clip ? _clip->sampleRate() : 0,
                        std::memory_order_release);
      if (frame() > static_cast<double>(total))
        put(static_cast<double>(total));
    }
  }

  int read(float *out, int frames, int channels) override {
    std::lock_guard lock(_clipMutex);
    const size_t totalFrames = _totalFrames.load(std::memory_order_acquire);
    // No samples yet: a start waits for them rather than passing unheard.
    if (totalFrames == 0)
      return 0;
    // A pause and a start in one block: what plays gives way first.
    Taken pause, start;
    const int until = take(_pause, frames, pause);
    const int from = take(_start, frames, start);
    const int end = std::min(until, from);
    int heard = 0;
    int fadeFrom = 0; // one that is not over yet goes on
    if (!paused()) {
      heard = play(out, 0, end, channels);
      // One that is over there has nothing left to break off.
      if (heard == end && end < frames && (_loop.load() || !atEnd())) {
        cut();
        fadeFrom = end;
      }
      if (until < frames)
        settle(pause.asked, true);
    }
    if (until < frames)
      _pause.taken.store(pause.turn, std::memory_order_release);
    if (from < frames) {
      std::fill(out + static_cast<size_t>(heard) * channels,
                out + static_cast<size_t>(from) * channels, 0.0f);
      const bool begun = begin(start);
      // Only now: until it plays, it is still to start.
      _start.taken.store(start.turn, std::memory_order_release);
      if (begun)
        heard = from + play(out, from, frames, channels);
    }
    return fade(out, fadeFrom, heard, frames, channels);
  }

  bool isFinished() const override { return false; }

  void setPaused(bool paused) {
    schedule(_start, kNone, 0.0);
    schedule(_pause, kNone, 0.0);
    uint64_t state = _state.load(std::memory_order_relaxed);
    while (!_state.compare_exchange_weak(
        state, stateOf((state >> 1) + 1, paused), std::memory_order_acq_rel)) {
    }
  }
  bool paused() const { return _state.load(std::memory_order_acquire) & 1u; }
  // Start at `phase` (frames into the clip) on mix frame `mixFrame`. What plays
  // goes on until then.
  void startAt(int64_t mixFrame, double phase) {
    schedule(_pause, kNone, 0.0);
    schedule(_start, mixFrame, phase);
  }
  // Paused from mix frame `mixFrame` on.
  void pauseAt(int64_t mixFrame) { schedule(_pause, mixFrame, 0.0); }
  // Frames further along, from the next block on.
  void nudge(double frames) {
    _nudged.fetch_add(frames, std::memory_order_acq_rel);
  }
  bool startPending() const {
    return _start.frame.load(std::memory_order_acquire) != kNone &&
           _start.taken.load(std::memory_order_acquire) !=
               _start.turn.load(std::memory_order_acquire);
  }
  // Before the samples arrive the frame is kept as asked; setClip brings it
  // within the clip.
  void setFrame(double frame) {
    const size_t total = totalFrames();
    frame = std::max(frame, 0.0);
    if (total > 0)
      frame = std::min(frame, static_cast<double>(total));
    put(frame);
  }
  double frame() const {
    const uint64_t puts = _puts.load(std::memory_order_acquire);
    return puts != _ranPuts.load(std::memory_order_acquire)
               ? _putPhase.load(std::memory_order_acquire)
               : _ranPhase.load(std::memory_order_acquire);
  }
  // Where it is on frame `mixFrame` of the mix clock, which is no whole one.
  double frameAt(double mixFrame) const {
    double frame = 0.0, on = 0.0, step = 0.0;
    uint32_t before = 0;
    do {
      before = _told.load(std::memory_order_acquire);
      frame = _toldPhase.load(std::memory_order_relaxed);
      on = _toldFrame.load(std::memory_order_relaxed);
      step = _toldStep.load(std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_acquire);
    } while ((before & 1u) || _told.load(std::memory_order_relaxed) != before);
    // It stands, or was put elsewhere since.
    if (paused() || frame != this->frame())
      return this->frame();
    const Range part = range();
    const auto end = static_cast<double>(part.end);
    frame = std::max(0.0, frame + (mixFrame - on) * step);
    if (frame < end)
      return frame;
    return _loop.load(std::memory_order_acquire) ? wrapped(frame, part) : end;
  }
  // With no samples yet nothing has ended.
  bool atEnd() const {
    return totalFrames() > 0 && frame() >= static_cast<double>(range().end);
  }
  // What is looped, and where it ends looping or not.
  struct Range {
    int64_t first = 0;
    int64_t end = 0;
  };
  Range range() const {
    const auto total = static_cast<int64_t>(totalFrames());
    const double rate = sampleRate();
    const auto end = std::llround(_loopEnd.load() * rate);
    const auto first = std::llround(_loopStart.load() * rate);
    Range range{0, end > 0 && end < total ? end : total};
    if (first < range.end)
      range.first = first;
    return range;
  }
  size_t totalFrames() const {
    return _totalFrames.load(std::memory_order_acquire);
  }
  int sampleRate() const { return _sampleRate.load(std::memory_order_acquire); }
  void setRate(double rate) { _rate.store(rate, std::memory_order_release); }
  void setTempo(double tempo) { _tempo.store(tempo); }
  void setKeepPitch(bool keepPitch) { _keepPitch.store(keepPitch); }
  void setLoop(bool loop) { _loop.store(loop, std::memory_order_release); }
  void setLoopRange(double start, double end) {
    _loopStart.store(start);
    _loopEnd.store(end);
  }

private:
  static constexpr int64_t kNone = INT64_MIN;
  static constexpr int kMaxChannels = 64;
  static constexpr int kRun = 256; // frames read at a time at another speed

  // What is to happen on a frame of the mix clock, and as of which command. Its
  // turn is a new one each time, and odd while it is written; `taken` is the
  // last the device thread was done with.
  struct Scheduled {
    std::atomic<int64_t> frame{kNone};
    std::atomic<double> phase{0.0};
    std::atomic<uint64_t> asked{0};
    std::atomic<uint64_t> turn{0};
    std::atomic<uint64_t> taken{0};
  };
  // Nothing is to happen any more at kNone.
  void schedule(Scheduled &what, int64_t mixFrame, double phase) {
    what.turn.fetch_add(1, std::memory_order_acq_rel);
    what.phase.store(phase, std::memory_order_release);
    what.asked.store(_state.load(std::memory_order_acquire) >> 1,
                     std::memory_order_release);
    what.frame.store(mixFrame, std::memory_order_release);
    what.turn.fetch_add(1, std::memory_order_acq_rel);
  }
  static uint64_t stateOf(uint64_t asked, bool paused) {
    return asked << 1 | (paused ? 1u : 0u);
  }
  // The playhead goes to `phase`, whatever block is being read.
  void put(double phase) {
    _putPhase.store(phase, std::memory_order_release);
    _puts.fetch_add(1, std::memory_order_acq_rel);
  }

  // --- The device thread's -------------------------------------------------

  // One that was taken: how late, in frames.
  struct Taken {
    double phase = 0.0;
    uint64_t asked = 0;
    uint64_t turn = 0;
    int64_t late = 0;
  };
  // The frame of this block that `what` falls on; `frames` when there is none,
  // or it is still to come.
  int take(const Scheduled &what, int frames, Taken &taken) const {
    taken.turn = what.turn.load(std::memory_order_acquire);
    if (taken.turn == what.taken.load(std::memory_order_relaxed))
      return frames;
    const int64_t frame = what.frame.load(std::memory_order_acquire);
    if (frame == kNone || !_clock)
      return frames;
    const int64_t offset = frame - _clock->mixFrame();
    if (offset >= frames)
      return frames;
    taken.phase = what.phase.load(std::memory_order_acquire);
    taken.asked = what.asked.load(std::memory_order_acquire);
    taken.late = std::max<int64_t>(-offset, 0);
    // Told otherwise meanwhile: what that is, the next block takes.
    if ((taken.turn & 1u) ||
        what.turn.load(std::memory_order_acquire) != taken.turn)
      return frames;
    return static_cast<int>(std::max<int64_t>(offset, 0));
  }
  // Paused or not from here on, unless told so or otherwise since `asked`.
  bool settle(uint64_t asked, bool paused) {
    uint64_t state = _state.load(std::memory_order_acquire);
    while (state >> 1 == asked)
      if (_state.compare_exchange_weak(state, stateOf(asked, paused),
                                       std::memory_order_acq_rel))
        return true;
    return false;
  }
  // The playhead got to `phase`, unless put elsewhere since there were `puts`.
  void ran(double phase, uint64_t puts) {
    _ranPhase.store(phase, std::memory_order_release);
    _ranPuts.store(puts, std::memory_order_release);
  }

  // Frames of the clip in one of this block.
  double moves() const {
    const double rate = _rate.load(std::memory_order_acquire);
    const double tempo = _tempo.load();
    if (tempo <= 0.0 || !_clock)
      return rate;
    return rate * _clock->blockMusic().perFrame * _clock->sampleRate() * 60.0 /
           tempo;
  }
  // The playhead went somewhere it does not lead to.
  void jump() {
    _isVaried = false;
    _hasLapped = false;
  }

  // Puts the playhead where the start that was taken is. False when the clip is
  // over by now, or it was told to pause or play since.
  bool begin(const Taken &start) {
    // Told too late, it begins where it would have been.
    double phase = start.phase + static_cast<double>(start.late) * moves();
    const Range part = range();
    const auto end = static_cast<double>(part.end);
    if (phase >= end && _loop.load())
      phase = wrapped(phase, part);
    // Before it is settled: where a pause after that puts it is not missed.
    const uint64_t puts = _puts.load(std::memory_order_acquire);
    if (!settle(start.asked, phase >= end))
      return false;
    jump();
    ran(phase, puts);
    return phase < end;
  }

  static double wrapped(double phase, const Range &part) {
    const auto first = static_cast<double>(part.first);
    return first +
           std::fmod(phase - first, static_cast<double>(part.end) - first);
  }

  // Frames [from, to) of the block, from the playhead on; how many there were.
  int play(float *out, int from, int to, int channels) {
    const uint64_t puts = _puts.load(std::memory_order_acquire);
    double phase = _ranPhase.load(std::memory_order_relaxed);
    if (puts != _ranPuts.load(std::memory_order_relaxed)) {
      phase = _putPhase.load(std::memory_order_acquire);
      jump();
    }
    // Paused since this block began, and maybe put there to be paused at.
    const uint64_t state = _state.load(std::memory_order_acquire);
    if (state & 1u)
      return 0;
    phase =
        std::max(0.0, phase + _nudged.exchange(0.0, std::memory_order_acq_rel));
    const double step = moves();
    // It stands still, which is not heard.
    if (step <= 0.0) {
      if (!std::exchange(_isStill, true))
        cut();
      return 0;
    }
    _isStill = false;
    const Range part = range();
    const auto end = static_cast<double>(part.end);
    const bool loop = _loop.load(std::memory_order_acquire);
    const bool keepsPitch = _keepPitch.load();
    int f = from;
    while (f < to) {
      if (phase >= end) {
        if (!loop)
          break;
        phase = wrapped(phase, part);
        _hasLapped = true;
      }
      int count = std::min(to - f, kRun);
      if (const double left = std::ceil((end - phase) / step); left < count)
        count = static_cast<int>(left);
      run(out + static_cast<size_t>(f) * channels, channels, count, phase, step,
          loop, part, keepsPitch);
      phase += step * count;
      f += count;
    }
    if (_clock) {
      _told.fetch_add(1, std::memory_order_acq_rel);
      _toldPhase.store(phase, std::memory_order_relaxed);
      _toldFrame.store(static_cast<double>(_clock->mixFrame() + f),
                       std::memory_order_relaxed);
      _toldStep.store(step, std::memory_order_relaxed);
      _told.fetch_add(1, std::memory_order_release);
    }
    ran(phase, puts);
    if (f > from) {
      const float *last = out + static_cast<size_t>(f - 1) * channels;
      _lastChannels = std::min(channels, kMaxChannels);
      std::copy_n(last, _lastChannels, _last.begin());
    }
    if (f < to)
      settle(state >> 1, true); // reached the end
    return f - from;
  }

  // `count` frames of the clip from `phase` on, which is within its end.
  void run(float *out, int channels, int count, double phase, double moves,
           bool loop, const Range &part, bool keepsPitch) {
    const float *pcm = _clip->samples()->data();
    const int clipChannels = _clip->channels();
    if (!_isVaried && moves == 1.0 && phase == std::floor(phase)) {
      phMapAudioChannels(pcm + static_cast<size_t>(phase) * clipChannels,
                         clipChannels, out, channels, count);
      return;
    }
    if (!std::exchange(_isVaried, true))
      _speed.reset();
    const int64_t span = part.end - part.first;
    _speed.read(
        [&](int channel, int64_t frame) {
          if (loop && frame >= part.end)
            frame = part.first + (frame - part.first) % span;
          else if (loop && _hasLapped && frame < part.first)
            frame = part.end - 1 - (part.first - 1 - frame) % span;
          return frame >= 0 && frame < part.end
                     ? pcm[frame * clipChannels + channel]
                     : 0.0f;
        },
        phase, moves, keepsPitch, _scratch.data(), count);
    phMapAudioChannels(_scratch.data(), clipChannels, out, channels, count);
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
  PhAudioSpeed _speed;
  std::vector<float> _scratch;
  bool _isVaried = false;  // read by _speed, until it jumps
  bool _hasLapped = false; // what is before the loop is then its end
  bool _isStill = false;

  std::mutex _clipMutex;
  std::shared_ptr<const PhAudioClip> _clip;
  const PhAudioServer *_clock;
  std::atomic<size_t> _totalFrames{0};
  std::atomic<int> _sampleRate{0};
  // How many times it was told to pause or play, and whether it is paused.
  std::atomic<uint64_t> _state{stateOf(0, true)};
  // The playhead, in frames: where it was put last and how many times it was,
  // and how far the device thread got, having seen that many.
  std::atomic<double> _putPhase{0.0};
  std::atomic<uint64_t> _puts{0};
  std::atomic<double> _ranPhase{0.0};
  std::atomic<uint64_t> _ranPuts{0};
  // Where it was on which frame of the mix clock, and how much of the clip goes
  // by in one: read together, and odd while they are written.
  std::atomic<uint32_t> _told{0};
  std::atomic<double> _toldPhase{0.0};
  std::atomic<double> _toldFrame{0.0};
  std::atomic<double> _toldStep{0.0};
  std::atomic<double> _nudged{0.0};
  std::atomic<double> _rate{1.0};
  std::atomic<double> _tempo{0.0};
  std::atomic<double> _loopStart{0.0}; // seconds
  std::atomic<double> _loopEnd{0.0};
  std::atomic<bool> _keepPitch{true};
  std::atomic<bool> _loop{false};
  Scheduled _start;
  Scheduled _pause;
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
  double tempo = 0.0;
  bool keepPitch = true;
  double loopStart = 0.0;
  double loopEnd = 0.0;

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
  _impl->voice->setTempo(_impl->tempo);
  _impl->voice->setKeepPitch(_impl->keepPitch);
  _impl->voice->setLoopRange(_impl->loopStart, _impl->loopEnd);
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
  // In this order: it is no longer to start once it plays.
  if (_impl->voice->startPending() || !_impl->voice->paused())
    return PhPlaybackState::Playing;
  if (_impl->voice->atEnd())
    return PhPlaybackState::Ended;
  return _impl->voice->frame() > 0.0 ? PhPlaybackState::Paused
                                     : PhPlaybackState::Stopped;
}

double PhAudioPlayer::position() const {
  return _impl->voice ? _impl->toSeconds(_impl->voice->frame()) : 0.0;
}

double PhAudioPlayer::positionAt(double mixTime) const {
  if (!_impl->voice || !_impl->server)
    return position();
  return _impl->toSeconds(
      _impl->voice->frameAt(mixTime * _impl->server->sampleRate()));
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
  _impl->rate = std::isfinite(rate) ? std::max(0.0, rate) : 1.0;
  if (_impl->voice)
    _impl->voice->setRate(_impl->rate);
}
double PhAudioPlayer::rate() const { return _impl->rate; }

void PhAudioPlayer::setTempo(double tempo) {
  _impl->tempo = std::isfinite(tempo) ? std::max(0.0, tempo) : 0.0;
  if (_impl->voice)
    _impl->voice->setTempo(_impl->tempo);
}
double PhAudioPlayer::tempo() const { return _impl->tempo; }

double PhAudioPlayer::speed() const {
  return _impl->tempo > 0.0 && _impl->server
             ? _impl->rate * _impl->server->music().tempo() / _impl->tempo
             : _impl->rate;
}

void PhAudioPlayer::setKeepPitch(bool keepPitch) {
  _impl->keepPitch = keepPitch;
  if (_impl->voice)
    _impl->voice->setKeepPitch(keepPitch);
}
bool PhAudioPlayer::keepPitch() const { return _impl->keepPitch; }

void PhAudioPlayer::setLoopRange(double start, double end) {
  _impl->loopStart = std::isfinite(start) ? std::max(0.0, start) : 0.0;
  _impl->loopEnd = std::isfinite(end) ? std::max(0.0, end) : 0.0;
  if (_impl->voice)
    _impl->voice->setLoopRange(_impl->loopStart, _impl->loopEnd);
}
PhPlayRange PhAudioPlayer::range() const {
  if (!_impl->voice)
    return {};
  const PhClipVoice::Range range = _impl->voice->range();
  return {_impl->toSeconds(static_cast<double>(range.first)),
          _impl->toSeconds(static_cast<double>(range.end))};
}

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

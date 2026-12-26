#include "media/PhMediaPlayer.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "audio/dsp/PhAudioEvents.hpp"
#include "audio/dsp/PhAudioSpeed.hpp"
#include "core/PhImage.hpp"
#include "core/PhLease.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransport.hpp"
#include "media/PhMediaDecoder.hpp"
#include "media/PhVideoReading.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/media/PhMovieResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr int kChunkFrames = 2048;
constexpr int kMaxVideoFrames = 16;
// How near the target a cue has to have decoded: about a frame of picture,
// and as much sound ahead of it.
constexpr double kCueTolerance = 0.05;
// How far past the clock a driven show has the pictures decoded.
constexpr double kDrivenAhead = 0.25;
// No moment to be paused at.
constexpr double kNever = std::numeric_limits<double>::infinity();
// Faster than this the sound of it would not be in the ring.
constexpr double kFastest = 8.0;
// The same place in a movie, for telling one from the next.
constexpr double kSamePlace = 1e-6;

// Where in a movie it is at any moment of the mix clock: at `position` at
// `time`, and on from there at its rate, or at that of the music.
struct Line {
  double time = 0.0; // seconds on the mix clock
  double position = 0.0;
  double rate = 1.0;
  double tempo = 0.0;   // what it was recorded at; 0 goes by time
  double counted = 0.0; // by the tempo of the music, at `time`
  bool starts = true;   // it stands at `position` until then
  bool isKept = false;  // the sound goes by it, and not by itself

  bool isVaried() const { return rate != 1.0 || tempo > 0.0; }
  double at(double when, double countedThen) const {
    double elapsed =
        tempo > 0.0 ? (countedThen - counted) * 60.0 / tempo : when - time;
    if (starts)
      elapsed = std::max(0.0, elapsed);
    return position + elapsed * rate;
  }
};
} // namespace

// Ring buffer bridging the decode thread (producer) and the audio device
// callback (consumer). Tracks consumed frames as the audio playback clock.
//
// Anchored to the mix clock (startAt), it plays what the anchor says belongs
// in each block rather than whatever is next in the ring: silence up to a start
// that falls inside the block, and a skip over whatever is behind -- the audio
// before the seek target that a keyframe seek lands on, a start told too late,
// samples that came late after the decoder fell behind. All three are the same
// correction, so a movie stays on the sample the clock gave it.
//
// At another speed than it was recorded at, it is read around where the anchor
// says instead (PhAudioSpeed), which takes some of what has been played as
// well: that is kept in the ring behind the head.
class PhMediaSoundSource : public PhAudioSource {
public:
  // `ready(holds)`: whether a block can be played, told whether the ring has
  // the whole of it: it can when what it lacks is not on its way.
  PhMediaSoundSource(int capacityFrames, int channels, int sampleRate,
                     const PhAudioServer *clock, std::string name,
                     std::function<bool(bool)> ready)
      : _ring(static_cast<size_t>(capacityFrames + kBehind) * channels),
        _capacity(static_cast<size_t>(capacityFrames) * channels),
        _scratch(_capacity), _channels(channels), _sampleRate(sampleRate),
        _clock(clock), _name(std::move(name)), _ready(std::move(ready)) {
    _speed.prepare(channels);
  }

  int channels() const { return _channels; }
  int sampleRate() const { return _sampleRate; }

  int spaceFrames() {
    std::lock_guard lock(_mtx);
    return static_cast<int>((_capacity - _count) / _channels);
  }

  // The media time the ring holds audio up to.
  double bufferedUntil() {
    std::lock_guard lock(_mtx);
    return endLocked();
  }
  // The media time of the next block, when nothing anchors it.
  double nextSec() {
    std::lock_guard lock(_mtx);
    std::lock_guard clockLock(_clockMtx);
    return _baseSec + static_cast<double>(_headAt) / _sampleRate;
  }
  // Whether nothing of what was pushed is left to be heard.
  bool isSpent() {
    std::lock_guard lock(_mtx);
    return _count == 0;
  }
  // Whether it is played at another speed, or has been since the last reset.
  bool isVaried() const { return _varied.load(); }

  // `pts` is the media time of the first frame, when known. The first push
  // after a reset says where the ring starts: a seek lands where the picture
  // can start, and the sound around it need not start there too. The first
  // push after lap() is put where its time says, after what the last lap left
  // in the ring: a track a little shorter or longer than the movie would
  // otherwise move the sound off the picture by that much every lap. What comes
  // before the lap begins is let go.
  //
  // False when the silence up to there did not fit: the same is to be pushed
  // again once there is room.
  bool push(const float *data, int frames, double pts) {
    std::lock_guard lock(_mtx);
    const bool fresh = std::exchange(_fresh, false);
    if (fresh && pts >= 0.0) {
      std::lock_guard clockLock(_clockMtx);
      _baseSec = pts;
    } else if (_aligning && pts >= 0.0) {
      // The lap's first sample, or this one if it comes after it.
      const int64_t gap =
          std::llround((std::max(pts, _lapSec) - endLocked()) * _sampleRate);
      for (int64_t i = 0; i < gap * _channels; ++i) {
        if (_count >= _capacity)
          return false;
        put(0.0f);
      }
      const int64_t skip = std::clamp<int64_t>(
          std::llround((endLocked() - pts) * _sampleRate), 0, frames);
      data += skip * _channels;
      frames -= static_cast<int>(skip);
      _aligning = frames == 0;
    } else {
      _aligning = false;
    }
    const size_t n = static_cast<size_t>(frames) * _channels;
    for (size_t i = 0; i < n && _count < _capacity; ++i)
      put(data[i]);
    return true;
  }

  // The decoder went back to where a looping movie goes round, which is `sec`
  // on: what it pushes next continues the ring rather than starting it again.
  void lap(double sec) {
    std::lock_guard lock(_mtx);
    _lapSec = sec;
    _aligning = true;
  }

  int read(float *out, int frames, int channels) override {
    // To be paused in this block, it gives no more than up to there: the rest
    // stays in the ring for when it goes on. Read first: what stops it forgets
    // the pause last (setPlaying).
    const int64_t pause = _pauseFrame.load();
    if (!_playing.load())
      return 0;
    const int64_t left =
        pause == kNoFrame ? INT64_MAX : pause - _clock->mixFrame();
    if (left <= 0)
      return 0;
    frames = static_cast<int>(std::min<int64_t>(frames, left));
    // Real time never waits here: this is the audio thread.
    if (PhShowClock::isDriven())
      PhShowClock::waitUntil(_name, [&] { return _ready(holds(frames)); });
    std::lock_guard lock(_mtx);

    // The stream was decoded at the device's layout, so the usual path writes
    // straight out of the ring. A device reopened at a different channel count
    // goes through the scratch, which is sized once at construction so the
    // mapping never allocates on the audio thread.
    float *dst = out;
    if (channels != _channels) {
      frames =
          std::min<int>(frames, static_cast<int>(_scratch.size() / _channels));
      dst = _scratch.data();
    }

    const Line line = lineOfBlock(frames);
    // Stopped meanwhile, there is no line any more either.
    if (!_playing.load())
      return 0;
    if (!_varied.load() && line.isKept && line.isVaried()) {
      _varied.store(true);
      _speed.reset();
      _next = static_cast<double>(_headAt);
      _placed = true;
    }
    const Played block = _varied.load() ? playVaried(dst, frames, line)
                                        : playPlain(dst, frames, line);
    const int lead = block.lead;
    const int written = block.frames > 0 ? lead + block.frames : 0;
    // It goes away within the last few milliseconds, which is no click.
    const auto fade = static_cast<int64_t>(0.005 * _sampleRate);
    for (int f = 0; left - written < fade && f < written; ++f)
      if (left - f < fade)
        for (int c = 0; c < _channels; ++c)
          dst[static_cast<size_t>(f) * _channels + c] *=
              static_cast<float>(left - f) / static_cast<float>(fade);
    if (dst != out)
      phMapAudioChannels(dst, _channels, out, channels, written);

    {
      std::lock_guard clockLock(_clockMtx);
      _blockFrom = block.from;
      _blockTo = block.to;
      _blockSeconds = static_cast<double>(block.frames) / _sampleRate;
      // The ring's first sample in this block plays `lead` frames into it.
      _blockTime = PhShowClock::now() +
                   std::llround(static_cast<double>(lead) / _sampleRate * 1e9);
    }
    pushTap(dst + static_cast<size_t>(lead) * _channels,
            static_cast<size_t>(block.frames) * _channels);
    return written;
  }

  // Graph-side tap: drain everything played since the last call. Returns
  // interleaved samples (empty when nothing was played).
  std::vector<float> drainTap() {
    std::lock_guard lock(_tapMtx);
    std::vector<float> out(std::move(_tap));
    _tap.clear();
    return out;
  }

  // Flush and rebase the clock to `sec` (after a seek).
  void reset(double sec) {
    std::lock_guard lock(_mtx);
    _head = 0;
    _count = 0;
    _past = 0;
    _headAt = 0;
    _fresh = true;
    _aligning = false;
    _varied.store(false);
    _placed = false;
    std::lock_guard clockLock(_clockMtx);
    _blockFrom = 0.0;
    _blockTo = 0.0;
    _blockSeconds = 0.0;
    _baseSec = sec;
  }

  // Where playback is, in seconds. The device takes samples a block at a time
  // (10ms on WASAPI), so a count of what it has taken moves in steps, and a
  // 60fps reader sees it jump by up to a block -- which picks video frames
  // unevenly: two at once, then none. So the block last handed over is taken
  // to play out over its own duration, and the clock moves through it with
  // wall time. It stops at the block's end if the next one is late, so it never
  // runs ahead of the samples actually delivered, nor backwards.
  double clockSec() const {
    std::lock_guard clockLock(_clockMtx);
    double played = _blockFrom;
    if (_blockSeconds > 0.0) {
      const double elapsed =
          static_cast<double>(PhShowClock::now() - _blockTime) * 1e-9;
      played += (_blockTo - _blockFrom) *
                std::clamp(elapsed / _blockSeconds, 0.0, 1.0);
    }
    return _baseSec + played / _sampleRate;
  }

  void setPlaying(bool playing) {
    if (!playing)
      _playing.store(false);
    {
      std::lock_guard clockLock(_clockMtx);
      _line.isKept = false;
    }
    _pauseFrame.store(kNoFrame);
    if (playing)
      _playing.store(true);
  }

  // Play what `line` says is heard at each moment. The ring runs on through a
  // loop's laps (lap()), so the line does not wrap. It leaves a pause that was
  // told ahead.
  void follow(const Line &line) {
    {
      std::lock_guard clockLock(_clockMtx);
      _line = line;
      _line.isKept = true;
      _isCounted = false;
    }
    _playing.store(true);
  }
  // Nothing from mix frame `mixFrame` on; kNoFrame lets it go on.
  void pauseAt(int64_t mixFrame) { _pauseFrame.store(mixFrame); }
  static constexpr int64_t kNoFrame = INT64_MIN;
  // The next block is taken from where the anchor then says.
  void nudge(double seconds) {
    std::lock_guard clockLock(_clockMtx);
    _line.position += seconds;
  }
  void setKeepPitch(bool keepPitch) { _keepPitch.store(keepPitch); }

private:
  // How much of what was played is still there.
  static constexpr int kBehind =
      static_cast<int>(PhAudioSpeed::behind(kFastest)) + 4;

  struct Played {
    int lead = 0;                // frames of silence first
    int frames = 0;              // and then of sound
    double from = 0.0, to = 0.0; // in the frames of the ring
  };

  // --- With _mtx held ------------------------------------------------------

  void put(float sample) {
    _ring[(_head + _count) % _ring.size()] = sample;
    ++_count;
  }
  double endLocked() const {
    std::lock_guard clockLock(_clockMtx);
    return _baseSec + static_cast<double>(
                          _headAt + static_cast<int64_t>(_count / _channels)) /
                          _sampleRate;
  }
  // The head `frames` further, or as far as there is something.
  void advance(int64_t frames) {
    const int64_t moved = std::clamp<int64_t>(
        frames, 0, static_cast<int64_t>(_count / _channels));
    const size_t samples = static_cast<size_t>(moved) * _channels;
    _head = (_head + samples) % _ring.size();
    _count -= samples;
    _headAt += moved;
    _past = std::min<int64_t>(_past + moved, kBehind);
  }

  // The line, with what the music had counted when it started: known for
  // certain only once that is in a block.
  Line lineOfBlock(int frames) {
    std::lock_guard clockLock(_clockMtx);
    if (!_isCounted && _line.tempo > 0.0 && _clock) {
      const PhAudioTransport &music = _clock->blockMusic();
      const double wait =
          _line.time * _sampleRate - static_cast<double>(_clock->mixFrame());
      _line.counted = music.counted + wait * music.perFrame;
      _isCounted = wait < frames;
    }
    return _line;
  }
  // Where in the ring's frames the line is, `frames` into this block.
  double placeOf(const Line &line, int frames) const {
    const PhAudioTransport &music = _clock->blockMusic();
    const double sec =
        line.at(static_cast<double>(_clock->mixFrame() + frames) / _sampleRate,
                music.counted + frames * music.perFrame);
    std::lock_guard clockLock(_clockMtx);
    return (sec - _baseSec) * _sampleRate;
  }
  // How far the start is into the block.
  int64_t leadOf(const Line &line) const {
    return line.starts
               ? std::llround(line.time * _sampleRate) - _clock->mixFrame()
               : 0;
  }

  // As it was recorded, straight out of the ring.
  Played playPlain(float *out, int frames, const Line &line) {
    Played block;
    // Where the anchor puts this block, against where the ring is.
    if (const int64_t ahead = anchorOffset(line); ahead < 0)
      block.lead = static_cast<int>(std::min<int64_t>(-ahead, frames));
    else
      advance(ahead);
    std::fill_n(out, static_cast<size_t>(block.lead) * _channels, 0.0f);

    const size_t samples =
        std::min(static_cast<size_t>(frames - block.lead) * _channels, _count);
    float *played = out + static_cast<size_t>(block.lead) * _channels;
    for (size_t i = 0; i < samples; ++i)
      played[i] = _ring[(_head + i) % _ring.size()];
    block.frames = static_cast<int>(samples / _channels);
    block.from = static_cast<double>(_headAt);
    advance(block.frames);
    block.to = static_cast<double>(_headAt);
    return block;
  }

  // At a speed of its own, around where the line is.
  Played playVaried(float *out, int frames, const Line &line) {
    Played block;
    block.lead = static_cast<int>(std::clamp<int64_t>(leadOf(line), 0, frames));
    std::fill_n(out, static_cast<size_t>(block.lead) * _channels, 0.0f);
    const int count = frames - block.lead;
    if (count == 0)
      return block;

    const double place = placeOf(line, block.lead);
    double moves = (placeOf(line, frames) - place) / count;
    const float target = moves > 0.0 ? 1.0f : 0.0f;
    // A little beside where it should be, it is there by the end of the block;
    // that is not heard, and a break would be.
    if (const double off = place - _next;
        _placed && std::abs(off) < 0.005 * _sampleRate) {
      moves += std::clamp(off / count, -0.5 * moves, 0.5 * moves);
    } else {
      _next = place;
      _speed.reset();
    }
    _placed = true;
    advance(static_cast<int64_t>(std::floor(_next)) - _headAt);

    const auto held = static_cast<int64_t>(_count / _channels);
    const double from = _next - static_cast<double>(_headAt);
    block.from = _next;
    _next += moves * count;
    block.to = _next;
    // Nothing left that reaches into it, or standing still.
    if (from - PhAudioSpeed::behind(moves) > static_cast<double>(held) ||
        (target == 0.0f && _open == 0.0f)) {
      return {block.lead, 0, block.from, block.to};
    }
    const auto size = static_cast<int64_t>(_ring.size());
    const auto head = static_cast<int64_t>(_head);
    float *played = out + static_cast<size_t>(block.lead) * _channels;
    _speed.read(
        [&](int channel, int64_t frame) {
          if (frame < -_past || frame >= held)
            return 0.0f;
          return _ring[static_cast<size_t>(
              (head + frame * _channels + channel + size) % size)];
        },
        from, moves, _keepPitch.load(), played, count);
    if (_open != target || target == 0.0f) {
      const float step = (target - _open) / static_cast<float>(count);
      for (int f = 0; f < count; ++f)
        for (int c = 0; c < _channels; ++c)
          played[f * _channels + c] *= _open + step * static_cast<float>(f);
      _open = target;
    }
    advance(static_cast<int64_t>(std::floor(_next)) - _headAt);
    block.frames = count;
    return block;
  }

  // Whether the ring has the whole of the next block of `frames`, with what
  // the anchor has it skip first.
  bool holds(int frames) {
    std::lock_guard lock(_mtx);
    const auto held = static_cast<int64_t>(_count / _channels);
    // Never all of it: the decoder pushes a chunk at a time.
    const auto most = static_cast<int64_t>(_capacity / _channels / 2);
    const Line line = lineOfBlock(frames);
    if (!_varied.load() && !(line.isKept && line.isVaried()))
      return held >= std::min(frames + anchorOffset(line), most);
    const double from = placeOf(line, 0);
    const double to = placeOf(line, frames);
    const double until = to + PhAudioSpeed::ahead((to - from) / frames) + 3.0;
    return held >=
           std::min(static_cast<int64_t>(std::ceil(until)) - _headAt, most);
  }

  // Frames the ring is ahead of the anchor at this block's first frame:
  // positive is late (skip that much), negative is early (that much silence).
  // Requires _mtx.
  int64_t anchorOffset(const Line &line) const {
    if (!line.isKept || !_clock)
      return 0;
    // Counted from its start, which may be still to come.
    const double expected =
        line.position +
        static_cast<double>(_clock->mixFrame() -
                            std::llround(line.time * _sampleRate)) /
            _sampleRate;
    std::lock_guard clockLock(_clockMtx);
    return std::llround((expected - _baseSec) * _sampleRate) - _headAt;
  }

  // Copy just-played samples into the graph tap, capped at ~0.5s so a stalled
  // graph consumer drops the oldest audio instead of growing unbounded.
  void pushTap(const float *data, size_t samples) {
    if (samples == 0)
      return;
    std::lock_guard lock(_tapMtx);
    const size_t cap = static_cast<size_t>(_sampleRate / 2) * _channels;
    _tap.insert(_tap.end(), data, data + samples);
    if (_tap.size() > cap)
      _tap.erase(_tap.begin(), _tap.begin() + (_tap.size() - cap));
  }

  std::mutex _mtx;
  std::vector<float> _ring;
  size_t _capacity;            // samples of it to be played
  std::vector<float> _scratch; // channel mapping staging, sized once
  size_t _head = 0;
  size_t _count = 0;      // samples currently buffered
  int64_t _headAt = 0;    // which frame since the last reset the head is
  int64_t _past = 0;      // frames behind it that are still there
  bool _fresh = true;     // nothing pushed since the last reset
  bool _aligning = false; // nothing of the lap pushed since it began
  double _lapSec = 0.0;
  // At another speed: where it has got to, and whether it has been anywhere.
  PhAudioSpeed _speed;
  double _next = 0.0;
  bool _placed = false;
  float _open = 1.0f; // 0 while it stands still
  std::atomic<bool> _varied{false};
  std::atomic<bool> _keepPitch{true};
  int _channels;
  int _sampleRate;
  const PhAudioServer *_clock;
  std::string _name;
  std::function<bool(bool)> _ready;
  // The playback clock: the frames of the latest block, how long it plays, and
  // when it was handed over. Guarded separately from the ring so a reader
  // of the clock never waits on a decode-side push.
  mutable std::mutex _clockMtx;
  double _blockFrom = 0.0;
  double _blockTo = 0.0;
  double _blockSeconds = 0.0;
  int64_t _blockTime = 0; // PhShowClock
  double _baseSec = 0.0;
  Line _line;
  bool _isCounted = false; // by the music, at its start
  std::atomic<bool> _playing{false};
  std::atomic<int64_t> _pauseFrame{kNoFrame};

  std::mutex _tapMtx;
  std::vector<float> _tap; // interleaved, drained by the graph thread
};

struct PhMediaPlayer::Impl {
  PhRef<PhMovieResource> source;
  PhLease<PhMovieResource> use; // while active
  std::string sourcePath;       // fallback when no source ref
  bool active = false;
  bool loop = false;
  bool autoPlay = false;
  // Whether the owner takes GPU-ready compressed frames (see the decoder).
  bool acceptCompressedVideo = false;
  std::string audioBus; // empty = the master mix
  bool mute = false;
  float volume = 1.0f;
  std::atomic<double> rate{1.0};
  std::atomic<double> tempo{0.0};
  bool keepPitch = true;
  double loopStart = 0.0;
  double loopEnd = 0.0; // 0 is the end of the movie

  PhMediaDecoder decoder;
  PhMediaDecoder::Info info;
  bool audioEnabled = false; // audio decoded AND a device exists
  std::unique_ptr<PhMediaSoundSource> soundSource;

  std::atomic<PhPlaybackState> state{PhPlaybackState::Stopped};
  const PhAudioServer *server = nullptr;

  // Anchored to the mix clock, by playAt() or because it goes at another speed
  // than it was recorded at: the picture follows the line rather than the
  // movie's own sound or the wall.
  std::atomic<bool> anchored{false};
  mutable std::mutex lineMutex;
  Line line;
  // To be anchored where the wall clock is held, as soon as that is decoded.
  std::atomic<bool> launching{false};
  // Which clock it goes by and what that says are changed together, and read so
  // by the other thread. Locked within commandMutex, never around it.
  std::mutex clockMutex;

  // To be paused at that moment of the mix clock, where it will have got to
  // `pausePosition`: the decode thread does it, while commands come on others.
  std::mutex commandMutex;
  std::atomic<double> pauseMoment{kNever};
  std::atomic<double> pausePosition{kNever};

  // A looping movie's laps are not wound back: every clock, every queued
  // picture and the sound ring run on past the end, each lap the length of what
  // is looped further on, and only position() is brought round into the movie.
  // Wound back, the decoder -- which reaches the end first, by as much as it
  // reads ahead -- would be decoding the next lap while the clock still read
  // the last one, and every picture it made would be thrown away as stale.
  // lapOffset is the decode thread's; lapped says one has happened since the
  // last seek.
  double lapOffset = 0.0;
  std::atomic<bool> lapped{false};
  // What is looped, as it was at that seek.
  std::atomic<double> rangeStart{0.0};
  std::atomic<double> rangeEnd{0.0}; // 0 while the length is not known

  // Where in the movie a clock reading is.
  double mediaTime(double t) const {
    const double end = rangeEnd.load();
    if (end <= 0.0 || t < end)
      return t;
    if (!loop && !lapped.load())
      return end;
    const double start = rangeStart.load();
    return start + std::fmod(t - start, end - start);
  }
  // Whether it ends before the movie does, or goes back to somewhere in it.
  bool isPart() const {
    return loopStart > 0.0 || (loopEnd > 0.0 && loopEnd < info.duration);
  }
  void takeRange() {
    const double end =
        loopEnd > 0.0 && loopEnd < info.duration ? loopEnd : info.duration;
    rangeEnd.store(end);
    rangeStart.store(loopStart < end ? std::max(0.0, loopStart) : 0.0);
  }
  // A place told by a command: past the end of what is looped, it is where it
  // has gone round to.
  double brought(double position) const {
    return loop && isPart() ? mediaTime(position) : position;
  }

  float effectiveGain() const { return mute ? 0.0f : volume; }

  std::string resolvePath() const {
    if (source && !source->sourcePath().empty())
      return source->sourcePath();
    return sourcePath;
  }

  // Video frame queue (decode thread -> render thread). `pts` is on the clocks'
  // time, laps included; `mediaPts` is where in the movie the picture is.
  struct VideoFrame {
    double pts;
    double mediaPts;
    std::shared_ptr<PhImage> image;
  };
  mutable std::mutex videoMutex;
  std::deque<VideoFrame> videoQueue;
  std::shared_ptr<PhImage> currentFrame;
  // The presentation time of currentFrame, and how many times it has changed.
  double currentPts = 0.0;
  uint64_t frameCount = 0;
  // How to read the pictures, and currentFrame read so: the one of
  // `shownCount`, by the reading of `shownRevision`.
  std::shared_ptr<const PhVideoReading> reading;
  std::shared_ptr<const PhImage> shown;
  uint64_t shownCount = 0;
  uint64_t shownRevision = 0;
  // Nothing taken since the queue was emptied (opened, or a seek). The first
  // picture then shows whatever the clock says: a decoder's first frame can be
  // stamped a little after the place it was sent to (an MP4 edit list a
  // hardware decoder does not apply), and a held clock never reaches it -- a
  // cued movie would show nothing, or what it showed before the seek.
  bool fresh = true;

  // Decode thread.
  std::jthread thread;
  // Where the last seek was asked to go, how many were, and the last of them
  // the decode thread is done with: another may be asked for while it is at
  // one. Asked for with commandMutex held.
  std::atomic<double> seekTarget{0.0};
  std::atomic<uint64_t> seekAsked{0};
  std::atomic<uint64_t> seekDone{0};
  bool isSeeking() const { return seekDone.load() != seekAsked.load(); }
  // Its two streams' ends, mirrored for cue readiness.
  std::atomic<bool> videoEnded{false};
  std::atomic<bool> audioEnded{false};

  // The show's clock (used when there is no audio master).
  std::mutex wallMutex;
  double wallBase = 0.0;
  int64_t wallStart = 0;
  bool wallRunning = false;

  std::vector<float> audioScratch;

  bool useAudioClock() const { return audioEnabled && soundSource; }

  double wallNow() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning)
      return wallBase;
    const double elapsed =
        static_cast<double>(PhShowClock::now() - wallStart) * 1e-9;
    return wallBase + elapsed * rate.load();
  }

  void wallSet(double sec, bool running) {
    std::lock_guard lock(wallMutex);
    wallBase = sec;
    wallStart = PhShowClock::now();
    wallRunning = running;
  }

  void wallResume() {
    std::lock_guard lock(wallMutex);
    if (!wallRunning) {
      wallStart = PhShowClock::now();
      wallRunning = true;
    }
  }

  double masterClock() {
    const std::lock_guard lock(clockMutex);
    return std::min(runningClock(), pausePosition.load());
  }

  // With clockMutex held.
  double runningClock() {
    if (anchored.load())
      return anchoredClock();
    if (launching.load())
      return wallNow();
    // Held: the wall clock is set where it stopped, or where a seek went.
    const PhPlaybackState st = state.load();
    if (st == PhPlaybackState::Paused || st == PhPlaybackState::Stopped)
      return wallNow();
    return useAudioClock() ? soundSource->clockSec() : wallNow();
  }

  double anchoredClock() const { return lineAt(server->mixTime()); }
  double lineAt(double mixTime) const {
    const std::lock_guard lock(lineMutex);
    return line.at(mixTime,
                   line.tempo > 0.0 ? server->music().counted(mixTime) : 0.0);
  }
  // On the line from here on; with commandMutex held.
  void anchor(double mixTime, double position, bool starts) {
    const Line next{mixTime,
                    position,
                    rate.load(),
                    tempo.load(),
                    server->music().counted(mixTime),
                    starts};
    {
      const std::lock_guard clockLock(clockMutex);
      const std::lock_guard lock(lineMutex);
      line = next;
      launching.store(false);
      anchored.store(true);
    }
    if (soundSource)
      soundSource->follow(next);
  }
  double nextBlock() const {
    return static_cast<double>(server->mixFrame()) / server->sampleRate();
  }

  // At another speed than it was recorded at, or it has been, and what is in
  // the ring goes on from that.
  bool isVaried() const {
    return server && (rate.load() != 1.0 || tempo.load() > 0.0 ||
                      (soundSource && soundSource->isVaried()));
  }
  double speed() const {
    const double beats = tempo.load();
    return rate.load() *
           (beats > 0.0 && server ? server->music().tempo() / beats : 1.0);
  }
  // How far past the clock what is decoded has to be for a speed.
  double soundAhead() const {
    const double fast = std::min(speed(), kFastest);
    return soundSource && isVaried()
               ? PhAudioSpeed::ahead(fast) / soundSource->sampleRate() +
                     kCueTolerance * fast
               : 0.0;
  }
  double drivenAhead() const {
    return kDrivenAhead * std::max(1.0, speed()) + soundAhead();
  }

  bool isCued() {
    if (isSeeking())
      return false;
    // A keyframe seek lands before the target, so what has been decoded since
    // has to reach it -- a queue of frames before it is not ready.
    const double target = seekTarget.load();
    const bool video = !info.hasVideo || videoEnded.load() ||
                       videoQueuedUntil() >= target - kCueTolerance;
    const bool audio = !soundSource || audioEnded.load() ||
                       soundSource->bufferedUntil() >=
                           target + std::max(kCueTolerance, soundAhead());
    return video && audio;
  }

  // Held at `position` until it is decoded, and on from there.
  void launchFrom(double position) {
    if (soundSource)
      soundSource->setPlaying(false);
    const std::lock_guard lock(clockMutex);
    anchored.store(false);
    launching.store(true);
    wallSet(position, false);
  }
  void launchIfReady() {
    if (!launching.load() || !isCued())
      return;
    const std::lock_guard lock(commandMutex);
    if (launching.load() && isCued() &&
        state.load() == PhPlaybackState::Playing)
      anchor(nextBlock(), wallNow(), true);
  }

  // What the music had counted at a start or will have at a pause is known for
  // certain only as they come: the tempo may be another by then.
  void keepCount() {
    if (tempo.load() <= 0.0 || !anchored.load())
      return;
    const std::lock_guard lock(commandMutex);
    if (!anchored.load())
      return;
    {
      const std::lock_guard lineLock(lineMutex);
      if (line.starts && server->mixTime() < line.time)
        line.counted = server->music().counted(line.time);
    }
    if (pauseMoment.load() != kNever)
      pausePosition.store(lineAt(pauseMoment.load()));
  }

  // Goes on from where it is at another speed.
  void retime(const std::function<void()> &change) {
    const std::lock_guard lock(commandMutex);
    if (!server || launching.load() ||
        state.load() != PhPlaybackState::Playing) {
      const std::lock_guard wallLock(wallMutex);
      if (wallRunning) {
        const int64_t now = PhShowClock::now();
        wallBase += static_cast<double>(now - wallStart) * 1e-9 * rate.load();
        wallStart = now;
      }
      change();
      return;
    }
    double time = nextBlock();
    double position = 0.0;
    bool starts = false;
    if (anchored.load()) {
      const std::lock_guard lineLock(lineMutex);
      starts = line.starts && server->mixTime() < line.time;
      if (starts) {
        time = line.time;
        position = line.position;
      }
    } else {
      position = useAudioClock() ? soundSource->nextSec()
                                 : wallNow() + time - server->mixTime();
    }
    if (anchored.load() && !starts)
      position = lineAt(time);
    change();
    if (!anchored.load() && !isVaried())
      return;
    if (!anchored.load() && !isCued()) {
      launchFrom(position);
      return;
    }
    anchor(time, position, starts);
    if (pauseMoment.load() != kNever)
      pausePosition.store(lineAt(pauseMoment.load()));
  }

  // Something else is looped: what is decoded ahead is of what was before.
  void relay(const std::function<void()> &change) {
    const std::lock_guard lock(commandMutex);
    const bool wasPart = isPart();
    const double time = server ? nextBlock() : 0.0;
    const bool held =
        anchored.load() && state.load() == PhPlaybackState::Playing;
    bool starts = false;
    if (held) {
      const std::lock_guard lineLock(lineMutex);
      starts = line.starts && server->mixTime() < line.time;
    }
    const double at = mediaTime(held && !starts ? lineAt(time) : masterClock());
    change();
    if (info.duration <= 0.0 || !(wasPart || isPart()))
      return;
    takeRange();
    const double to = brought(at);
    goTo(to);
    if (held)
      anchor(starts ? line.time : time, to, starts);
    else if (state.load() == PhPlaybackState::Playing && isVaried())
      launchFrom(to);
    // It stops on the same moment, which is another place now.
    if (pauseMoment.load() != kNever)
      pausePosition.store(anchored.load()
                              ? lineAt(pauseMoment.load())
                              : to + pauseMoment.load() - server->mixTime());
  }

  // Whether the last of it has been seen and heard.
  bool isOver() {
    if (launching.load())
      return false;
    const bool heard = !useAudioClock() || soundSource->isSpent();
    // Its own sound was its clock, and that has stopped.
    if (heard && useAudioClock() && !anchored.load())
      return true;
    return heard && videoQueuedUntil() <= masterClock();
  }

  // Back on the movie's own clock, from where the anchor had got to. The ring
  // is left alone: what is in it is still the next audio.
  void releaseAnchor() {
    const std::lock_guard lock(clockMutex);
    if (!anchored.load())
      return;
    wallSet(anchoredClock(), true);
    anchored.store(false);
  }

  // The commands; each with commandMutex held.
  void goTo(double seconds) {
    seekTarget.store(seconds);
    seekAsked.fetch_add(1);
  }
  // It is not to be paused after all.
  void keepOn() {
    pauseMoment.store(kNever);
    pausePosition.store(kNever);
    if (soundSource)
      soundSource->pauseAt(PhMediaSoundSource::kNoFrame);
  }
  void pause() { hold(PhPlaybackState::Paused, masterClock()); }
  // It stands at `position`. The pause it was told is forgotten last: until it
  // stands, it is still to come.
  void hold(PhPlaybackState as, double position) {
    if (soundSource)
      soundSource->setPlaying(false);
    {
      const std::lock_guard lock(clockMutex);
      anchored.store(false);
      launching.store(false);
      state.store(as);
      wallSet(position, false);
    }
    keepOn();
  }
  void pauseIfDue() {
    if (pauseMoment.load() == kNever || server->mixTime() < pauseMoment.load())
      return;
    const std::lock_guard lock(commandMutex);
    if (server->mixTime() < pauseMoment.load())
      return;
    if (state.load() == PhPlaybackState::Playing)
      pause();
    else
      keepOn();
  }

  void clearVideo() {
    std::lock_guard lock(videoMutex);
    videoQueue.clear();
    fresh = true;
  }

  // Move the queue's front into currentFrame. **Counting belongs with the
  // assignment**, never beside a call to this: two threads take frames -- the
  // consumer to show one, the decode thread to make room -- and a consumer
  // watching the count has to see the change whichever one caused it. Counting
  // at only one of the two call sites means the frames the other took are
  // assigned but never announced, so they are silently never displayed.
  // Requires videoMutex.
  void takeFrontLocked() {
    currentFrame = videoQueue.front().image;
    currentPts = videoQueue.front().mediaPts;
    videoQueue.pop_front();
    ++frameCount;
    fresh = false;
  }

  // currentFrame as it is to be read. Requires videoMutex.
  std::shared_ptr<const PhImage> pictureLocked() {
    // The decoder has seen to it when it converts.
    if (!reading || !currentFrame || !acceptCompressedVideo)
      return currentFrame;
    uint64_t revision = 0;
    const PhVideoReading::Choice choice = reading->get(&revision);
    if (revision != shownRevision) {
      shownRevision = revision;
      ++frameCount;
    }
    if (choice == PhVideoReading::Choice{}) {
      shown.reset();
      return currentFrame;
    }
    if (!shown || shownCount != frameCount) {
      shown = choice.read(currentFrame);
      shownCount = frameCount;
    }
    return shown;
  }

  void dropStaleVideo(double clk) {
    std::lock_guard lock(videoMutex);
    while (videoQueue.size() > 1 && videoQueue.front().pts < clk)
      takeFrontLocked();
  }

  int videoCount() {
    std::lock_guard lock(videoMutex);
    return static_cast<int>(videoQueue.size());
  }

  std::string name() const {
    return source ? source->name() : PhFilePath::shorten(resolvePath());
  }

  // Whether the picture the clock names is known: one after it has been
  // decoded, or there are no more to come.
  bool pictureSettled() {
    if (isSeeking())
      return false;
    // Looping, the end is where the next lap's first picture comes.
    if (videoEnded.load() && !(loop && info.duration > 0.0))
      return true;
    return videoQueuedUntil() > masterClock();
  }

  // Whether a block of sound can be played: the ring holds it, or has all of
  // it that is coming.
  bool soundReady(bool holds) {
    // What it holds until a seek is done is from before it.
    if (isSeeking())
      return false;
    if (holds)
      return true;
    if (!audioEnded.load())
      return false;
    if (!loop)
      return true;
    // The next lap's sound comes once the pictures have ended too, and until
    // they are this far on, that may be about to happen.
    return info.hasVideo && !videoEnded.load() &&
           videoQueuedUntil() > masterClock() + drivenAhead() / 2;
  }

  // The media time the queue holds pictures up to.
  double videoQueuedUntil() {
    std::lock_guard lock(videoMutex);
    return videoQueue.empty() ? -1.0 : videoQueue.back().pts;
  }

  // The seek that was asked for as number `asked`.
  void doSeek(double sec, uint64_t asked) {
    videoEnded.store(false);
    audioEnded.store(false);
    lapOffset = 0.0;
    lapped.store(false);
    double landed = sec;
    decoder.seek(sec, &landed);
    clearVideo();
    if (soundSource)
      soundSource->reset(landed);
    // The picture is held at the target, not at the keyframe the seek landed
    // on, so the frames decoded on the way are let go as they arrive. Not when
    // it was sent elsewhere meanwhile: that one is next.
    const std::lock_guard lock(commandMutex);
    if (seekAsked.load() == asked) {
      const std::lock_guard clockLock(clockMutex);
      wallSet(sec,
              state.load() == PhPlaybackState::Playing && !launching.load());
    }
    seekDone.store(asked);
  }

  // Back to where it goes round for the next lap, leaving what is queued and
  // the clocks where they are (see lapOffset).
  void doLap() {
    videoEnded.store(false);
    audioEnded.store(false);
    const double start = rangeStart.load();
    // A decoder gives no picture from before where it is sent, and the one seen
    // at the start may have begun before it: without that, the last of this lap
    // would stay until the next one. The sound from before is let go.
    const double reach =
        info.hasVideo && info.frameRate > 0.0 ? 1.5 / info.frameRate : 0.0;
    decoder.seek(std::max(0.0, start - reach), nullptr);
    lapOffset += rangeEnd.load() - start;
    lapped.store(true);
    if (soundSource)
      soundSource->lap(start + lapOffset);
  }

  void decodeLoop(std::stop_token stopToken);
};

void PhMediaPlayer::Impl::decodeLoop(std::stop_token stopToken) {
  double decVideoPts = 0.0;
  double decAudioPts = 0.0;
  bool decVideoEof = false;
  bool decAudioEof = false;
  const int audioChannels = soundSource ? soundSource->channels() : 0;
  const int audioSampleRate = soundSource ? soundSource->sampleRate() : 1;
  audioScratch.resize(static_cast<size_t>(kChunkFrames) * audioChannels);

  const bool hasVideo = info.hasVideo;
  const bool hasAudio = audioEnabled;
  // A picture from before what is looped: the last of them is the one to be
  // seen as it begins.
  std::shared_ptr<PhImage> before;
  // Sound the ring has not had the room for yet.
  int heldFrames = 0;
  double heldPts = 0.0;
  const auto queue = [&](double pts, std::shared_ptr<PhImage> image) {
    const std::lock_guard lock(videoMutex);
    videoQueue.push_back({pts + lapOffset, pts, std::move(image)});
  };
  // Whether something of the movie comes after what is played of it.
  const auto isCut = [&] {
    return rangeEnd.load() > 0.0 &&
           rangeEnd.load() < info.duration - kSamePlace;
  };

  while (!stopToken.stop_requested()) {
    keepCount();
    pauseIfDue();
    if (isSeeking()) {
      double target = 0.0;
      uint64_t asked = 0;
      {
        const std::lock_guard lock(commandMutex);
        target = seekTarget.load();
        asked = seekAsked.load();
      }
      before.reset();
      heldFrames = 0;
      doSeek(target, asked);
      decVideoEof = decAudioEof = false;
      decVideoPts = decAudioPts = target;
    }
    launchIfReady();

    PhPlaybackState st = state.load();
    if (st == PhPlaybackState::Ended) {
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
      continue;
    }

    // Free video room as the clock advances even without a display consumer.
    dropStaleVideo(masterClock());

    bool wantVideo = hasVideo && !decVideoEof;
    bool wantAudio = hasAudio && !decAudioEof;

    if (!wantVideo && !wantAudio) {
      if (loop && info.duration > 0.0) {
        doLap();
        decVideoEof = decAudioEof = false;
        decVideoPts = decAudioPts = rangeStart.load() + lapOffset;
      } else if (st == PhPlaybackState::Playing && isOver()) {
        // Unless a command came meanwhile.
        const std::lock_guard lock(commandMutex);
        if (!isSeeking() && state.load() == PhPlaybackState::Playing)
          state.store(PhPlaybackState::Ended);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      }
      continue;
    }

    // Read whichever stream is behind in presentation time.
    bool readVideo = wantVideo;
    if (wantVideo && wantAudio)
      readVideo = decVideoPts <= decAudioPts;

    if (readVideo) {
      // Driven, the sound of a whole frame may be waited for, and it lies
      // behind the pictures of that long in the file. So does that of a movie
      // that goes fast.
      if (videoCount() >= kMaxVideoFrames &&
          videoQueuedUntil() >=
              masterClock() +
                  (PhShowClock::isDriven() ? drivenAhead() : soundAhead())) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double pts = 0.0;
      auto image = decoder.readVideoFrame(&pts);
      const double start = lapped.load() ? rangeStart.load() : 0.0;
      if (image && pts < start - kSamePlace) {
        before = std::move(image);
        decVideoPts = pts + lapOffset;
        continue;
      }
      const bool isEnd =
          !image || (isCut() && pts >= rangeEnd.load() - kSamePlace);
      if (before && (isEnd || pts > start + kSamePlace))
        queue(start, std::move(before));
      before.reset();
      if (isEnd) {
        decVideoEof = true;
        videoEnded.store(true);
        continue;
      }
      decVideoPts = pts + lapOffset;
      queue(pts, std::move(image));
    } else {
      if (soundSource->spaceFrames() < kChunkFrames) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      double firstPts = heldPts;
      int n = heldFrames;
      if (n == 0) {
        firstPts = -1.0;
        n = decoder.readAudio(audioScratch.data(), kChunkFrames, &firstPts);
      }
      bool isEnd = n <= 0;
      if (!isEnd && isCut()) {
        const double from =
            firstPts >= 0.0 ? firstPts : decAudioPts - lapOffset;
        const int64_t left =
            std::llround((rangeEnd.load() - from) * audioSampleRate);
        if (left < n) {
          n = static_cast<int>(std::max<int64_t>(left, 0));
          isEnd = true;
        }
      }
      if (n > 0) {
        const double lapPts = firstPts >= 0.0 ? firstPts + lapOffset : -1.0;
        if (!soundSource->push(audioScratch.data(), n, lapPts)) {
          heldFrames = n;
          heldPts = firstPts;
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
          continue;
        }
        heldFrames = 0;
        decAudioPts = (lapPts >= 0.0 ? lapPts : decAudioPts) +
                      static_cast<double>(n) / audioSampleRate;
      }
      if (isEnd) {
        decAudioEof = true;
        audioEnded.store(true);
      }
    }
  }
}

PhMediaPlayer::PhMediaPlayer() : _impl(std::make_unique<Impl>()) {}

PhMediaPlayer::~PhMediaPlayer() { close(); }

void PhMediaPlayer::setSource(PhRef<PhMovieResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  const bool active = _impl->active;
  if (active)
    closeMedia();
  _impl->source = source;
  if (active) {
    _impl->use = PhLease(source.shared());
    openMedia();
  }
}

PhRef<PhMovieResource> PhMediaPlayer::source() const { return _impl->source; }

void PhMediaPlayer::setSourcePath(const std::string &path) {
  if (_impl->sourcePath == path)
    return;
  const bool active = _impl->active;
  if (active)
    closeMedia();
  _impl->sourcePath = path;
  if (active)
    openMedia();
}

const std::string &PhMediaPlayer::sourcePath() const {
  return _impl->sourcePath;
}

void PhMediaPlayer::setReading(std::shared_ptr<const PhVideoReading> reading) {
  const std::lock_guard lock(_impl->videoMutex);
  _impl->reading = std::move(reading);
}

bool PhMediaPlayer::open() {
  if (_impl->active)
    return isOpen();
  _impl->use = PhLease(_impl->source.shared());
  _impl->active = true;
  openMedia();
  return isOpen();
}

void PhMediaPlayer::close() {
  if (!_impl->active)
    return;
  closeMedia();
  _impl->use.reset();
  _impl->active = false;
}

bool PhMediaPlayer::isOpen() const { return _impl->decoder.isOpen(); }

void PhMediaPlayer::openMedia() {
  const std::string path = _impl->resolvePath();
  if (_impl->decoder.isOpen() || path.empty())
    return;

  // Whether a sound card is open is not asked. The mix is rendered either
  // way -- by the device, or by the server's own clock when there is none --
  // so the audio is read, its clock runs, and an output that carries sound
  // gets it on a machine that has no speakers at all.
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  const bool wantAudio = server != nullptr;
  _impl->server = server;

  _impl->decoder.setAcceptCompressedVideo(_impl->acceptCompressedVideo);
  _impl->decoder.setReading(_impl->reading);
  // The device decides the mixing format; the decoder resamples to it.
  const PhAudioFormat format = server ? server->format() : PhAudioFormat{};
  if (!_impl->decoder.open(path, /*video*/ true, wantAudio, format.sampleRate,
                           format.channels))
    return;

  _impl->info = _impl->decoder.info();
  _impl->audioEnabled = wantAudio && _impl->info.hasAudio;
  _impl->takeRange();
  if (_impl->audioEnabled) {
    _impl->soundSource = std::make_unique<PhMediaSoundSource>(
        format.sampleRate, format.channels, format.sampleRate, server,
        _impl->name(),
        [impl = _impl.get()](bool holds) { return impl->soundReady(holds); });
    _impl->soundSource->setGain(_impl->effectiveGain());
    _impl->soundSource->setKeepPitch(_impl->keepPitch);
    server->addSource(_impl->soundSource.get(), _impl->audioBus);
  }

  _impl->thread =
      std::jthread([this](std::stop_token st) { _impl->decodeLoop(st); });

  if (_impl->autoPlay)
    play();
}

void PhMediaPlayer::closeMedia() {
  _impl->thread.request_stop();
  if (_impl->thread.joinable())
    _impl->thread.join();

  if (_impl->soundSource) {
    if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>())
      server->removeSource(_impl->soundSource.get());
    _impl->soundSource.reset();
  }
  _impl->decoder.close();
  _impl->info = PhMediaDecoder::Info{};
  _impl->audioEnabled = false;
  _impl->keepOn();
  _impl->anchored.store(false);
  _impl->launching.store(false);
  _impl->state.store(PhPlaybackState::Stopped);
  _impl->wallSet(0.0, false);
  _impl->clearVideo();
  _impl->takeRange();
  _impl->lapOffset = 0.0;
  _impl->lapped.store(false);
}

bool PhMediaPlayer::hasVideo() const { return _impl->info.hasVideo; }
bool PhMediaPlayer::hasAudio() const { return _impl->audioEnabled; }
int PhMediaPlayer::videoWidth() const { return _impl->info.width; }
int PhMediaPlayer::videoHeight() const { return _impl->info.height; }
double PhMediaPlayer::duration() const { return _impl->info.duration; }

void PhMediaPlayer::play() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  // It is about to.
  if (_impl->launching.load())
    return;
  const bool isAgain = _impl->state.load() == PhPlaybackState::Ended;
  if (isAgain)
    _impl->goTo(0.0);
  if (_impl->isVaried()) {
    if (_impl->state.load() == PhPlaybackState::Playing &&
        _impl->anchored.load())
      return;
    _impl->launchFrom(isAgain ? 0.0 : _impl->masterClock());
    _impl->state.store(PhPlaybackState::Playing);
    return;
  }
  _impl->releaseAnchor();
  _impl->state.store(PhPlaybackState::Playing);
  _impl->wallResume();
  if (_impl->soundSource)
    _impl->soundSource->setPlaying(true);
}

void PhMediaPlayer::pause() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->pause();
}

void PhMediaPlayer::stop() {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->goTo(0.0);
  _impl->hold(PhPlaybackState::Stopped, 0.0);
}

void PhMediaPlayer::seek(double seconds) {
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  seconds = _impl->brought(seconds);
  // Over, it is no longer: it shows what is there, and goes on from it.
  if (_impl->state.load() == PhPlaybackState::Ended)
    _impl->hold(PhPlaybackState::Paused, seconds);
  _impl->goTo(seconds);
  if (_impl->state.load() != PhPlaybackState::Playing)
    return;
  // It goes on from there, and not where a line had it.
  if (_impl->isVaried()) {
    _impl->launchFrom(seconds);
  } else if (_impl->anchored.load()) {
    {
      const std::lock_guard clockLock(_impl->clockMutex);
      _impl->anchored.store(false);
      _impl->wallSet(seconds, true);
    }
    if (_impl->soundSource)
      _impl->soundSource->setPlaying(true);
  }
}

bool PhMediaPlayer::isCued() const { return !isOpen() || _impl->isCued(); }

void PhMediaPlayer::playAt(double mixTime, double position) {
  if (!_impl->server || !isOpen()) {
    seek(position);
    play();
    return;
  }
  const std::lock_guard lock(_impl->commandMutex);
  _impl->keepOn();
  position = _impl->brought(position);
  // Already cued there, the first samples are waiting in the ring; otherwise
  // the anchor skips whatever arrives late. A movie that has gone on since is
  // not there any more, nor one that has lapped, which is on a later lap's
  // time.
  if (!(isCued() && _impl->seekTarget.load() == position) ||
      _impl->lapped.load() || _impl->state.load() == PhPlaybackState::Ended ||
      std::abs(_impl->masterClock() - position) > kSamePlace)
    _impl->goTo(position);
  _impl->anchor(mixTime, position, true);
  _impl->state.store(PhPlaybackState::Playing);
}

bool PhMediaPlayer::pauseAt(double mixTime) {
  if (!_impl->server || !isOpen())
    return false;
  const std::lock_guard lock(_impl->commandMutex);
  if (_impl->state.load() != PhPlaybackState::Playing)
    return false;
  _impl->keepOn();
  // On its own clock it goes as fast as it was recorded.
  _impl->pausePosition.store(
      _impl->anchored.load()
          ? _impl->lineAt(std::max(mixTime, _impl->server->mixTime()))
          : _impl->masterClock() +
                std::max(0.0, mixTime - _impl->server->mixTime()));
  _impl->pauseMoment.store(mixTime);
  if (_impl->soundSource)
    _impl->soundSource->pauseAt(
        std::llround(mixTime * _impl->server->sampleRate()));
  return true;
}

void PhMediaPlayer::nudge(double seconds) {
  if (!_impl->anchored.load())
    return;
  {
    const std::lock_guard lock(_impl->lineMutex);
    _impl->line.position += seconds;
  }
  if (_impl->soundSource)
    _impl->soundSource->nudge(seconds);
}

PhPlaybackState PhMediaPlayer::playbackState() const {
  return _impl->state.load();
}

void PhMediaPlayer::setPlaying(bool playing) {
  if (playing)
    play();
  else
    pause();
}

double PhMediaPlayer::position() const {
  return _impl->mediaTime(_impl->masterClock());
}
double PhMediaPlayer::positionAt(double mixTime) const {
  if (!_impl->anchored.load())
    return position();
  return _impl->mediaTime(
      std::min(_impl->lineAt(mixTime), _impl->pausePosition.load()));
}

void PhMediaPlayer::setLoop(bool loop) {
  if (_impl->loop != loop)
    _impl->relay([&] { _impl->loop = loop; });
}
bool PhMediaPlayer::loop() const { return _impl->loop; }

void PhMediaPlayer::setAutoPlay(bool autoPlay) { _impl->autoPlay = autoPlay; }
bool PhMediaPlayer::autoPlay() const { return _impl->autoPlay; }

void PhMediaPlayer::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  // Adding a source again is how it changes bus.
  if (_impl->soundSource)
    if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>())
      server->addSource(_impl->soundSource.get(), _impl->audioBus);
}

void PhMediaPlayer::setAcceptCompressedVideo(bool accept) {
  _impl->acceptCompressedVideo = accept;
}
bool PhMediaPlayer::acceptCompressedVideo() const {
  return _impl->acceptCompressedVideo;
}

void PhMediaPlayer::setVolume(float volume) {
  _impl->volume = volume;
  if (_impl->soundSource)
    _impl->soundSource->setGain(_impl->effectiveGain());
}
float PhMediaPlayer::volume() const { return _impl->volume; }

void PhMediaPlayer::setMute(bool mute) {
  _impl->mute = mute;
  if (_impl->soundSource)
    _impl->soundSource->setGain(_impl->effectiveGain());
}
bool PhMediaPlayer::mute() const { return _impl->mute; }

void PhMediaPlayer::setRate(double rate) {
  rate = std::isfinite(rate) ? std::clamp(rate, 0.0, kFastest) : 1.0;
  if (_impl->rate.load() != rate)
    _impl->retime([&] { _impl->rate.store(rate); });
}
double PhMediaPlayer::rate() const { return _impl->rate.load(); }

void PhMediaPlayer::setTempo(double tempo) {
  tempo = std::isfinite(tempo) ? std::max(0.0, tempo) : 0.0;
  if (_impl->tempo.load() != tempo)
    _impl->retime([&] { _impl->tempo.store(tempo); });
}
double PhMediaPlayer::tempo() const { return _impl->tempo.load(); }
double PhMediaPlayer::speed() const { return _impl->speed(); }

void PhMediaPlayer::setKeepPitch(bool keepPitch) {
  _impl->keepPitch = keepPitch;
  if (_impl->soundSource)
    _impl->soundSource->setKeepPitch(keepPitch);
}
bool PhMediaPlayer::keepPitch() const { return _impl->keepPitch; }

void PhMediaPlayer::setLoopRange(double start, double end) {
  start = std::isfinite(start) ? std::max(0.0, start) : 0.0;
  end = std::isfinite(end) ? std::max(0.0, end) : 0.0;
  if (_impl->loopStart != start || _impl->loopEnd != end)
    _impl->relay([&] {
      _impl->loopStart = start;
      _impl->loopEnd = end;
    });
}
PhPlayRange PhMediaPlayer::range() const {
  return {_impl->rangeStart.load(), _impl->rangeEnd.load()};
}

uint64_t PhMediaPlayer::frameCount() const {
  std::lock_guard lock(_impl->videoMutex);
  return _impl->frameCount;
}

PhVideoFrame PhMediaPlayer::acquireFrame() {
  if (PhShowClock::isDriven() && _impl->info.hasVideo)
    PhShowClock::waitUntil(_impl->name(),
                           [this] { return _impl->pictureSettled(); });
  const double clk = _impl->masterClock();
  std::lock_guard lock(_impl->videoMutex);
  while (!_impl->videoQueue.empty() && _impl->videoQueue.front().pts <= clk)
    _impl->takeFrontLocked();
  if (_impl->fresh && !_impl->videoQueue.empty())
    _impl->takeFrontLocked();
  // The decoder allocates these; wrapping rather than copying is what keeps
  // that an implementation detail of the decode path. Pooling there is the
  // remaining half of this change.
  return phVideoFrameFromImage(_impl->pictureLocked(), _impl->currentPts);
}

std::shared_ptr<PhAudioBuffer> PhMediaPlayer::acquireAudioBuffer() {
  if (!_impl->soundSource)
    return nullptr;
  std::vector<float> samples = _impl->soundSource->drainTap();
  if (samples.empty())
    return nullptr;
  const int64_t ptsNs = static_cast<int64_t>(position() * 1'000'000'000.0);
  return std::make_shared<PhAudioBuffer>(
      std::move(samples), _impl->soundSource->channels(),
      _impl->soundSource->sampleRate(), ptsNs);
}

PH_REGISTRATION {
  PhEnum<PhPlaybackState>("PlaybackState")
      .module("Media")
      .value("Stopped", PhPlaybackState::Stopped)
      .value("Playing", PhPlaybackState::Playing)
      .value("Paused", PhPlaybackState::Paused)
      .value("Ended", PhPlaybackState::Ended);
}

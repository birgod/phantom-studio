#include "audio/PhMusicalClock.hpp"

#include "audio/PhMusicalText.hpp"
#include "audio/device/PhAudioServer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>

namespace {

// Where it was at a frame, and how it goes on from there.
struct Motion {
  bool playing = false;
  int64_t frame = 0;
  double quarter = 0.0;
  // Where it began to play; nothing before that is.
  double start = 0.0;
  double tempo = 120.0;
  int beats = 4;
  int unit = 4;
  int sampleRate = 48000;
  uint32_t jumps = 0;
  // What the tempo had counted at a frame.
  double counted = 0.0;
  int64_t countedAt = 0;

  double countedBy(double when) const {
    return counted + (when - static_cast<double>(countedAt)) * perFrame();
  }
  // From here on it counts at another tempo, or in other frames.
  void countFrom(int64_t when) {
    counted = countedBy(static_cast<double>(when));
    countedAt = when;
  }
  double perFrame() const { return tempo / 60.0 / sampleRate; }
  double at(double when) const {
    return playing ? quarter + (when - static_cast<double>(frame)) * perFrame()
                   : quarter;
  }
  double bar() const { return 4.0 * beats / unit; }
};

// Where it is told to go on from, at a frame that is still to come; or that it
// stops there, wherever it has got to.
struct Entry {
  int64_t frame = 0;
  double quarter = 0.0;
  bool stops = false;
};

Motion after(Motion motion, const Entry &entry) {
  if (entry.stops) {
    motion.quarter = motion.at(static_cast<double>(entry.frame));
    motion.frame = entry.frame;
    motion.playing = false;
    return motion;
  }
  motion.playing = true;
  motion.frame = entry.frame;
  motion.quarter = entry.quarter;
  motion.start = entry.quarter;
  ++motion.jumps;
  return motion;
}

// Further off than this, and it is somewhere else rather than late.
constexpr double kFarOff = 0.5;

} // namespace

struct PhMusicalClock::Impl {
  explicit Impl(const PhAudioServer &server) : server(server) {}

  const PhAudioServer &server;
  mutable std::mutex mutex;
  Motion motion;
  std::optional<Entry> next;

  // The same for the audio thread, which waits for nobody: a copy that was
  // being written is left, and the last one goes on.
  std::atomic<uint32_t> version{0}; // odd while it is written
  std::atomic<bool> playing{false};
  std::atomic<int64_t> frame{0};
  std::atomic<double> quarter{0.0};
  std::atomic<double> start{0.0};
  std::atomic<double> tempo{120.0};
  std::atomic<int> beats{4};
  std::atomic<int> unit{4};
  std::atomic<int> sampleRate{48000};
  std::atomic<uint32_t> jumps{0};
  std::atomic<double> counted{0.0};
  std::atomic<int64_t> countedAt{0};
  std::atomic<int64_t> nextFrame{-1}; // none
  std::atomic<double> nextQuarter{0.0};
  std::atomic<bool> nextStops{false};
  // One number, so nothing of it can be half new: the root, and the scale
  // above it.
  std::atomic<uint32_t> key{0};
  // The audio thread's own.
  Motion heard;
  std::optional<Entry> heardNext;

  // Under the lock, first of all: what was to come may have.
  void settle() {
    if (next && server.mixFrame() >= next->frame) {
      motion = after(motion, *next);
      next.reset();
    }
  }

  // Under the lock.
  void publish() {
    version.fetch_add(1);
    playing.store(motion.playing);
    frame.store(motion.frame);
    quarter.store(motion.quarter);
    start.store(motion.start);
    tempo.store(motion.tempo);
    beats.store(motion.beats);
    unit.store(motion.unit);
    sampleRate.store(motion.sampleRate);
    jumps.store(motion.jumps);
    counted.store(motion.counted);
    countedAt.store(motion.countedAt);
    nextFrame.store(next ? next->frame : -1);
    nextQuarter.store(next ? next->quarter : 0.0);
    nextStops.store(next && next->stops);
    version.fetch_add(1);
  }

  void read() {
    const uint32_t before = version.load();
    if (before & 1u)
      return;
    Motion now;
    now.playing = playing.load();
    now.frame = frame.load();
    now.quarter = quarter.load();
    now.start = start.load();
    now.tempo = tempo.load();
    now.beats = beats.load();
    now.unit = unit.load();
    now.sampleRate = sampleRate.load();
    now.jumps = jumps.load();
    now.counted = counted.load();
    now.countedAt = countedAt.load();
    const Entry entry{nextFrame.load(), nextQuarter.load(), nextStops.load()};
    if (version.load() != before)
      return;
    heard = now;
    heardNext = entry.frame >= 0 ? std::optional(entry) : std::nullopt;
  }

  // Not under the lock. Time passes as the mix is rendered, which it is only
  // once something wants it: a tempo is kept for lamps, too, where nothing is
  // heard.
  void wake() const {
    if (!server.isOpened())
      server.outputDevice();
  }

  double frameOf(double mixTime) const { return mixTime * motion.sampleRate; }

  // From the next block on it is counted from there. One still to start is
  // left to.
  void anchor() {
    motion.countFrom(std::max(motion.countedAt, server.mixFrame()));
    if (const int64_t next = server.mixFrame();
        motion.playing && next > motion.frame) {
      motion.quarter = motion.at(static_cast<double>(next));
      motion.frame = next;
    }
  }
  void goTo(double where) {
    next.reset();
    motion.quarter = where;
    motion.start = where;
    motion.frame = std::max(motion.frame, server.mixFrame());
    ++motion.jumps;
  }
};

PhMusicalClock::PhMusicalClock(const PhAudioServer &server)
    : _impl(std::make_unique<Impl>(server)) {}

PhMusicalClock::~PhMusicalClock() = default;

void PhMusicalClock::play(double mixTime) {
  _impl->wake();
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  Motion &motion = _impl->motion;
  if (motion.playing) {
    // One that was to stop goes on.
    if (_impl->next && _impl->next->stops) {
      _impl->next.reset();
      _impl->publish();
    }
    return;
  }
  _impl->next.reset();
  motion.frame = _impl->server.mixFrame();
  if (mixTime >= 0.0)
    motion.frame =
        std::max(motion.frame,
                 static_cast<int64_t>(std::llround(_impl->frameOf(mixTime))));
  motion.start = motion.quarter;
  motion.playing = true;
  ++motion.jumps;
  _impl->publish();
}

void PhMusicalClock::playAt(double quarter, double mixTime) {
  if (!std::isfinite(quarter) || !std::isfinite(mixTime))
    return;
  _impl->wake();
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  Motion &motion = _impl->motion;
  Entry entry{std::llround(_impl->frameOf(mixTime)), std::max(0.0, quarter),
              false};
  if (const int64_t first = _impl->server.mixFrame(); entry.frame < first) {
    entry.quarter +=
        static_cast<double>(first - entry.frame) * motion.perFrame();
    entry.frame = first;
  } else if (motion.playing && entry.frame > first) {
    _impl->next = entry;
    _impl->publish();
    return;
  }
  _impl->next.reset();
  motion = after(motion, entry);
  _impl->publish();
}

void PhMusicalClock::stop() {
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  const bool waited = _impl->next.has_value();
  _impl->next.reset();
  Motion &motion = _impl->motion;
  if (!motion.playing) {
    if (waited)
      _impl->publish();
    return;
  }
  _impl->anchor();
  motion.playing = false;
  _impl->publish();
}

void PhMusicalClock::stopAt(double mixTime) {
  if (!std::isfinite(mixTime))
    return;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settle();
    const int64_t frame = std::llround(_impl->frameOf(mixTime));
    if (!_impl->motion.playing)
      return;
    if (frame > _impl->server.mixFrame()) {
      _impl->next = Entry{.frame = frame, .stops = true};
      _impl->publish();
      return;
    }
  }
  stop();
}

void PhMusicalClock::seek(double quarter) {
  if (!std::isfinite(quarter))
    return;
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  _impl->goTo(std::max(0.0, quarter));
  _impl->publish();
}

bool PhMusicalClock::isPlaying() const {
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  return _impl->motion.playing;
}

double PhMusicalClock::tempo() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->motion.tempo;
}

void PhMusicalClock::setTempo(double tempo) {
  if (!std::isfinite(tempo))
    return;
  tempo = std::clamp(tempo, kSlowest, kFastest);
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  if (_impl->motion.tempo == tempo)
    return;
  _impl->anchor();
  _impl->motion.tempo = tempo;
  _impl->publish();
}

int PhMusicalClock::beatsPerBar() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->motion.beats;
}

int PhMusicalClock::beatUnit() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->motion.unit;
}

void PhMusicalClock::setTimeSignature(int beatsPerBar, int beatUnit) {
  beatsPerBar = std::clamp(beatsPerBar, 1, 64);
  beatUnit = std::clamp(beatUnit, 1, 64);
  std::lock_guard lock(_impl->mutex);
  _impl->motion.beats = beatsPerBar;
  _impl->motion.unit = beatUnit;
  _impl->publish();
}

double PhMusicalClock::position() const {
  return positionAt(_impl->server.mixTime());
}

double PhMusicalClock::positionAt(double mixTime) const {
  std::lock_guard lock(_impl->mutex);
  const bool isNext =
      _impl->next &&
      _impl->frameOf(mixTime) >= static_cast<double>(_impl->next->frame);
  const Motion motion =
      isNext ? after(_impl->motion, *_impl->next) : _impl->motion;
  // What a change is counted from is a little ahead of what is heard, and not
  // to be shown before.
  return std::max(motion.at(_impl->frameOf(mixTime)),
                  std::min(motion.start, motion.quarter));
}

double PhMusicalClock::counted(double mixTime) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->motion.countedBy(_impl->frameOf(mixTime));
}

PhMusicalClock::Place PhMusicalClock::place(double quarter) const {
  std::lock_guard lock(_impl->mutex);
  const Motion &motion = _impl->motion;
  // A hair before a beat is that beat.
  const double beats = std::max(0.0, quarter) * motion.unit / 4.0 + 1e-9;
  const double whole = std::floor(beats);
  Place place;
  place.bar = static_cast<int>(std::floor(whole / motion.beats)) + 1;
  place.beat = static_cast<int>(std::fmod(whole, motion.beats)) + 1;
  place.phase = std::clamp(beats - whole, 0.0, 1.0);
  return place;
}

std::optional<double> PhMusicalClock::nextLine(const PhMusicalLength &every,
                                               double mixTime) const {
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  const Motion &motion = _impl->motion;
  PhAudioTransport transport;
  transport.perFrame = motion.perFrame();
  transport.bar = motion.bar();
  const double step = every.quarters(transport, motion.sampleRate);
  if (!motion.playing || !(step > 0.0) || !std::isfinite(mixTime))
    return std::nullopt;
  const double at = std::max(motion.at(_impl->frameOf(mixTime)), motion.start);
  // A hair past a line is on it.
  return std::max(0.0, std::ceil(at / step - 1e-6)) * step;
}

std::optional<double> PhMusicalClock::momentOf(double quarter) const {
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  const Motion &motion = _impl->motion;
  if (!motion.playing || !std::isfinite(quarter))
    return std::nullopt;
  return (static_cast<double>(motion.frame) +
          (quarter - motion.quarter) / motion.perFrame()) /
         motion.sampleRate;
}

void PhMusicalClock::follow(double quarter, double mixTime, double tempo) {
  if (!std::isfinite(quarter) || !std::isfinite(mixTime) ||
      !std::isfinite(tempo))
    return;
  tempo = std::clamp(tempo, kSlowest, kFastest);
  _impl->wake();
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  Motion &motion = _impl->motion;
  _impl->next.reset();
  _impl->anchor();
  // Where the other will be when this next counts.
  const double ahead =
      (static_cast<double>(motion.frame) - _impl->frameOf(mixTime)) /
      motion.sampleRate;
  const double wanted = quarter + ahead * tempo / 60.0;
  const double off = wanted - motion.quarter;
  if (!motion.playing || std::abs(off) > kFarOff) {
    motion.playing = true;
    motion.tempo = tempo;
    _impl->goTo(std::max(0.0, wanted));
  } else {
    motion.tempo = std::clamp(tempo * (1.0 + off), kSlowest, kFastest);
  }
  _impl->publish();
}

int PhMusicalClock::root() const {
  return static_cast<int>(_impl->key.load() & 0xffu);
}

PhMusicalScale PhMusicalClock::scale() const {
  return static_cast<PhMusicalScale>(_impl->key.load() >> 8);
}

void PhMusicalClock::setKey(int root, PhMusicalScale scale) {
  if (scale == PhMusicalScale::Music)
    return; // it is what that asks for
  _impl->key.store(static_cast<uint32_t>(std::clamp(root, 0, 11)) |
                   static_cast<uint32_t>(scale) << 8);
}

PhAudioTransport PhMusicalClock::transport(int64_t frame, int frames) {
  _impl->read();
  // From the block it falls in, which is quiet until then.
  if (_impl->heardNext && _impl->heardNext->frame < frame + frames) {
    _impl->heard = after(_impl->heard, *_impl->heardNext);
    _impl->heardNext.reset();
  }
  const Motion &motion = _impl->heard;
  PhAudioTransport transport;
  transport.playing = motion.playing;
  transport.quarter = motion.at(static_cast<double>(frame));
  transport.start = motion.start;
  transport.perFrame = motion.perFrame();
  transport.bar = motion.bar();
  transport.jumps = motion.jumps;
  transport.frame = frame;
  transport.counted = motion.countedBy(static_cast<double>(frame));
  const uint32_t key = _impl->key.load();
  transport.keys = phMusicalKeys(static_cast<PhMusicalScale>(key >> 8),
                                 static_cast<int>(key & 0xffu), 0xfff);
  return transport;
}

void PhMusicalClock::setSampleRate(int sampleRate, int64_t frame) {
  if (sampleRate <= 0)
    return;
  std::lock_guard lock(_impl->mutex);
  _impl->settle();
  Motion &motion = _impl->motion;
  if (motion.sampleRate == sampleRate)
    return;
  if (motion.playing && frame > motion.frame) {
    motion.quarter = motion.at(static_cast<double>(frame));
    motion.frame = frame;
  }
  motion.countFrom(std::max(motion.countedAt, frame));
  motion.sampleRate = sampleRate;
  _impl->publish();
}

#include "animation/PhTimelinePlayer.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneTransport.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace {
// How far ahead a clip is handed its start: past the next audio block and the
// next evaluate, so the moment is still to come when the audio thread gets
// there. A player playing an earlier clip hands over this much early.
constexpr double kScheduleAhead = 0.1;
// How far ahead an upcoming clip's player is cued, so it is full by then.
constexpr double kCueAhead = 2.0;
// How long play() waits for its players; one still not ready catches up.
constexpr double kCueTimeout = 1.0;
// From deciding to start to the start, for every player to hear of it first.
constexpr double kStartLead = 0.05;
// Markers kept for a reader that looks late.
constexpr size_t kMarkersKept = 64;
// Jumps followed in one look: a loop shorter than a frame goes round no more
// often than this.
constexpr int kMostJumps = 32;
// What the clips of Music tracks are taken to name; no object's id.
const std::string kMusic = "\x01music";
} // namespace

void PhTimelinePlayer::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
  if (_overlay)
    overlayTakes();
}

void PhTimelinePlayer::setTimelineOverride(const PhTimeline *timeline) {
  _timelineOverride = timeline;
}

void PhTimelinePlayer::syncActivationBindings() {
  auto has = [&](const std::string &id) {
    for (const auto &b : _activationBindings)
      if (b.objectId() == id)
        return true;
    return false;
  };
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted || track.kind != PhTimelineTrackKind::Activation)
      continue;
    for (const auto &clip : track.clips)
      if (!clip.reference.empty() && !has(clip.reference))
        _activationBindings.emplace_back("active", clip.reference);
  }
}

void PhTimelinePlayer::setTransport(const std::string &reference,
                                    PhTransport *transport) {
  if (transport)
    _pinned[reference] = transport;
  else
    _pinned.erase(reference);
}

void PhTimelinePlayer::setMusic(std::shared_ptr<PhTransport> music) {
  _music = std::move(music);
}

PhTransport *PhTimelinePlayer::transport(const std::string &reference) const {
  if (reference == kMusic)
    return _music.get();
  if (auto it = _pinned.find(reference); it != _pinned.end())
    return it->second;
  auto it = _transports.find(reference);
  return it == _transports.end() ? nullptr : it->second;
}

template <typename F> void PhTimelinePlayer::forEachConducted(F &&f) const {
  for (const auto &track : activeTimeline().tracks()) {
    if (!track.muted && track.kind == PhTimelineTrackKind::Music && _music) {
      for (PhTimelineClip clip : track.clips) {
        clip.reference = kMusic;
        f(clip, *_music);
      }
      continue;
    }
    if (track.muted || (track.kind != PhTimelineTrackKind::Media &&
                        track.kind != PhTimelineTrackKind::Audio))
      continue;
    for (const auto &clip : track.clips)
      if (PhTransport *t = transport(clip.reference))
        f(clip, *t);
  }
}

void PhTimelinePlayer::setClock(Clock clock) {
  if (_state == PhPlaybackState::Playing && !_starting) {
    pause();
    _clock = std::move(clock);
    play();
    return;
  }
  _clock = std::move(clock);
}

void PhTimelinePlayer::advance(double deltaTime) { _ownClock += deltaTime; }

double PhTimelinePlayer::wrap(double time) const {
  const double dur = duration();
  if (dur <= 0.0)
    return std::max(time, 0.0);
  if (_loop) {
    time = std::fmod(time, dur);
    return time < 0.0 ? time + dur : time;
  }
  return std::clamp(time, 0.0, dur);
}

// ── Commands ────────────────────────────────────────────────────────────────

void PhTimelinePlayer::play() {
  if (_state == PhPlaybackState::Playing)
    return;
  if (_state == PhPlaybackState::Ended)
    _time = 0.0;
  _state = PhPlaybackState::Playing;
  _starting = true;
  _startAtGiven = false;
  _startAsked = now();
  _cueValid = false;
}

void PhTimelinePlayer::playAt(double mixTime, double position) {
  if (_state == PhPlaybackState::Playing)
    pause();
  _time = position;
  _heldAt.reset();
  _state = PhPlaybackState::Playing;
  _starting = true;
  _startAtGiven = true;
  _startAt = mixTime;
  _cueValid = false;
}

void PhTimelinePlayer::pause() {
  if (_state != PhPlaybackState::Playing)
    return;
  if (!_starting)
    _time = wrap(std::max(timeAt(now()), _anchorTime));
  _state = PhPlaybackState::Paused;
  _starting = false;
  pauseAll();
  // Cued again where it stopped, so playing on has nothing to wait for.
  _cueValid = false;
}

void PhTimelinePlayer::stop() {
  pause();
  endRanges();
  _time = 0.0;
  _heldAt.reset();
  _state = PhPlaybackState::Stopped;
}

void PhTimelinePlayer::seek(double seconds) {
  _heldAt.reset();
  if (_state == PhPlaybackState::Playing) {
    pause();
    _time = seconds;
    play();
    return;
  }
  _time = seconds;
}

void PhTimelinePlayer::cue(double position) {
  pause();
  _time = position;
  _heldAt.reset();
  _cueValid = false;
}

bool PhTimelinePlayer::isCued() const {
  if (!_cueValid)
    return false;
  for (const auto &reference : _cueing)
    if (PhTransport *t = transport(reference); t && !t->isCued())
      return false;
  return true;
}

PhPlaybackState PhTimelinePlayer::playbackState() const { return _state; }

void PhTimelinePlayer::setLoop(bool loop) {
  if (_state == PhPlaybackState::Playing && !_starting) {
    // Re-anchored where it is, so the time it has does not jump. What
    // is counted from there moves with it: a time some passes on would not be
    // reached once there are no more passes.
    const double clock = now();
    const double time = timeAt(clock);
    _anchorTime = wrap(time);
    _anchorClock = clock;
    const double passed = _loop ? time - _anchorTime : 0.0;
    _scheduledTo -= passed;
    _cuedTo -= passed;
    _markerFrom -= passed;
    _startedAt -= passed;
    _jumpCued.clear();
    for (auto &[_, start] : _pending)
      start -= passed;
  }
  _loop = loop;
}

void PhTimelinePlayer::setRate(double rate) {
  rate = std::max(rate, 1e-3);
  if (_state == PhPlaybackState::Playing && !_starting) {
    const double clock = now();
    _anchorTime = timeAt(clock);
    _anchorClock = clock;
  }
  _rate = rate;
}

// ── Conducting ──────────────────────────────────────────────────────────────

void PhTimelinePlayer::resolve(PhScene *scene) {
  syncActivationBindings();
  for (auto &b : _activationBindings)
    b.resolve(scene);

  const auto previous = std::exchange(_transports, {});
  if (scene)
    for (const auto &track : activeTimeline().tracks()) {
      if (track.kind != PhTimelineTrackKind::Media &&
          track.kind != PhTimelineTrackKind::Audio)
        continue;
      for (const auto &clip : track.clips)
        if (!clip.reference.empty() && !_pinned.contains(clip.reference))
          if (PhTransport *t = phFindTransport(scene, clip.reference))
            _transports[clip.reference] = t;
    }
  if (_transports != previous)
    joinNewcomers(previous);
}

// A player can turn up after the timeline has cued or started: a movie opens
// on its first frame, a node is added, a source is swapped. Cued, the timeline
// cues again. Playing, the newcomer joins where its clip has got to: started
// on the moment its clip began, so it is late, and catches up.
void PhTimelinePlayer::joinNewcomers(
    const std::map<std::string, PhTransport *> &previous) {
  if (_state != PhPlaybackState::Playing || _starting) {
    _cueValid = false;
    return;
  }
  const double time = timeAt(now());
  const double at = wrap(time);
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    const auto before = previous.find(clip.reference);
    if ((before != previous.end() && before->second == &t) ||
        _pinned.contains(clip.reference) || clip.reference == kMusic ||
        !clip.activeAt(at))
      return;
    // The unwrapped moment this pass of the clip began.
    const double began = time - (at - clip.start);
    t.playAt(clockAt(began), 0.0);
    if (std::find(_engaged.begin(), _engaged.end(), clip.reference) ==
        _engaged.end())
      _engaged.push_back(clip.reference);
  });
}

void PhTimelinePlayer::pauseAll() {
  forEachConducted([](const PhTimelineClip &, PhTransport &t) { t.pause(); });
  _pending.clear();
  _engaged.clear();
}

// Every player ready for `time`: the clip the playhead is over at the place
// it is over, and one starting soon at its beginning. The rest are quiet.
void PhTimelinePlayer::cueAt(double time) {
  pauseAll();
  _cueing.clear();
  auto cued = [&](const std::string &reference) {
    return std::find(_cueing.begin(), _cueing.end(), reference) !=
           _cueing.end();
  };
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (clip.activeAt(time)) {
      t.cue(clip.localTime(time));
      if (!cued(clip.reference))
        _cueing.push_back(clip.reference);
    }
  });
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (clip.start > time && clip.start <= time + kCueAhead &&
        !cued(clip.reference)) {
      t.cue(0.0);
      _cueing.push_back(clip.reference);
    }
  });
  _cuedAt = time;
  _cueValid = true;
}

// Start everything the playhead is over on `clock`, and count from there.
void PhTimelinePlayer::go(double clock) {
  _starting = false;
  _moved = true;
  _anchorClock = clock;
  _anchorTime = _time;
  // A marker the playhead starts on is played through, but for one that
  // stopped it there: that one has been.
  _markerFrom = _heldAt == _time ? _time : _time - 1e-9;
  _startedAt = _time;
  _heldAt.reset();
  _jumpCued.clear();
  updateRanges(false);
  _pending.clear();
  _engaged.clear();
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (!clip.activeAt(_time))
      return;
    t.playAt(clock, clip.localTime(_time));
    _engaged.push_back(clip.reference);
  });
  _scheduledTo = _time;
  _cuedTo = _time + kCueAhead;
}

// Calls `f(start)` for each time `clip` begins in (from, to], loops included.
template <typename F>
static void forEachStart(const PhTimelineClip &clip, double from, double to,
                         double loopLength, F &&f) {
  if (loopLength <= 0.0) {
    if (clip.start > from && clip.start <= to)
      f(clip.start);
    return;
  }
  double k = std::max(0.0, std::floor((from - clip.start) / loopLength) + 1.0);
  for (double start = clip.start + k * loopLength; start <= to;
       start = clip.start + (++k) * loopLength)
    if (start > from)
      f(start);
}

void PhTimelinePlayer::schedule(double until) {
  const double loopLength = _loop ? duration() : 0.0;
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    forEachStart(clip, _scheduledTo, until, loopLength, [&](double start) {
      t.playAt(clockAt(start), 0.0);
      _pending[clip.reference] = start;
    });
  });
  _scheduledTo = std::max(_scheduledTo, until);
}

bool PhTimelinePlayer::isBusy(const std::string &reference) const {
  return _pending.contains(reference) ||
         std::find(_engaged.begin(), _engaged.end(), reference) !=
             _engaged.end();
}

void PhTimelinePlayer::cueAhead(double until) {
  const double loopLength = _loop ? duration() : 0.0;
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    forEachStart(clip, _cuedTo, until, loopLength, [&](double) {
      // Still playing an earlier clip: its start will seek, and catch up.
      if (!isBusy(clip.reference))
        t.cue(0.0);
    });
  });
  _cuedTo = std::max(_cuedTo, until);
}

// Clips that have begun are playing; a player whose clip has ended, with no
// next one handed to it, is paused.
void PhTimelinePlayer::releaseFinished(double time) {
  for (auto it = _pending.begin(); it != _pending.end();) {
    if (it->second <= time) {
      if (std::find(_engaged.begin(), _engaged.end(), it->first) ==
          _engaged.end())
        _engaged.push_back(it->first);
      it = _pending.erase(it);
    } else {
      ++it;
    }
  }
  std::erase_if(_engaged, [&](const std::string &reference) {
    if (_pending.contains(reference))
      return false;
    bool covered = false;
    forEachConducted([&](const PhTimelineClip &clip, PhTransport &) {
      covered |= clip.reference == reference && clip.activeAt(_time);
    });
    if (covered)
      return false;
    if (PhTransport *t = transport(reference))
      t->pause();
    return true;
  });
}

void PhTimelinePlayer::follow(double clock) {
  double time = timeAt(clock);
  for (int jumps = 0; const auto turn = nextTurn(_markerFrom, time);) {
    fireMarkers(_markerFrom, turn->at);
    if (!turn->to) {
      holdAt(turn->at);
      return;
    }
    jump(*turn);
    if (++jumps == kMostJumps)
      _anchorClock = clock;
    time = timeAt(clock);
  }
  const double dur = duration();
  if (!_loop && dur > 0.0 && time >= dur) {
    fireMarkers(_markerFrom, dur);
    _time = dur;
    _state = PhPlaybackState::Ended;
    endRanges();
    pauseAll();
    _cueValid = false;
    return;
  }
  _time = wrap(std::max(time, _anchorTime));
  fireMarkers(_markerFrom, time);
  _markerFrom = std::max(_markerFrom, time);
  // What comes after it is stopped or taken elsewhere does not come.
  const auto turn = nextTurn(std::max(time, _markerFrom), time + kCueAhead);
  const double last = turn ? turn->at - 1e-9 : time + kCueAhead;
  schedule(std::min(time + kScheduleAhead, last));
  cueAhead(last);
  if (turn && turn->to)
    cueJump(*turn, time);
  releaseFinished(time);
}

// ── Stopping and jumping ────────────────────────────────────────────────────

std::optional<PhTimelinePlayer::Turn>
PhTimelinePlayer::nextTurn(double from, double to) const {
  if (_chase)
    return std::nullopt;
  const double dur = duration();
  const double loopLength = _loop ? dur : 0.0;
  if (!_loop && dur > 0.0)
    to = std::min(to, dur);
  from = std::max(from, _startedAt + 1e-9);
  std::optional<Turn> first;
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted || track.kind != PhTimelineTrackKind::Marker)
      continue;
    for (const auto &clip : track.clips) {
      std::optional<double> target;
      if (clip.action == PhTimelineMarkerAction::Jump)
        target = activeTimeline().markerTime(clip.jumpTo);
      if (clip.action != PhTimelineMarkerAction::Pause && !target)
        continue;
      forEachStart(clip, from, to, loopLength, [&](double start) {
        if (!first || start < first->at)
          first = Turn{start, target};
      });
    }
  }
  return first;
}

void PhTimelinePlayer::holdAt(double at) {
  _time = wrap(at);
  _heldAt = _time;
  _state = PhPlaybackState::Paused;
  pauseAll();
  _cueValid = false;
}

// On the moment the marker was reached, which has passed: the players are told
// that one too, and catch up.
void PhTimelinePlayer::jump(const Turn &turn) {
  const double clock = clockAt(turn.at);
  _time = wrap(*turn.to);
  std::vector<PhTransport *> goOn;
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (clip.activeAt(_time))
      goOn.push_back(&t);
  });
  forEachConducted([&](const PhTimelineClip &, PhTransport &t) {
    if (std::find(goOn.begin(), goOn.end(), &t) == goOn.end())
      t.pause();
  });
  go(clock);
  // Nothing past there is cued yet.
  _cuedTo = _time;
}

// The players that are idle until then, ready for where it goes on.
void PhTimelinePlayer::cueJump(const Turn &turn, double time) {
  const double loopLength = _loop ? duration() : 0.0;
  const double to = wrap(*turn.to);
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    const auto cued = _jumpCued.find(clip.reference);
    if (!clip.activeAt(to) || isBusy(clip.reference) ||
        (cued != _jumpCued.end() && cued->second == turn.at))
      return;
    bool plays = false;
    forEachConducted([&](const PhTimelineClip &other, PhTransport &) {
      if (other.reference == clip.reference)
        forEachStart(other, time, turn.at, loopLength,
                     [&](double) { plays = true; });
    });
    if (plays)
      return;
    t.cue(clip.localTime(to));
    _jumpCued[clip.reference] = turn.at;
  });
}

void PhTimelinePlayer::evaluate(PhScene *scene) {
  resolve(scene);
  const double clock = now();
  _moved = false;
  // As things are before they move on.
  const Readings readings = readWatched();
  const double before = _time;
  if (_chase)
    chase(clock);
  if (_starting) {
    if (!_cueValid)
      cueAt(_time);
    // With no player to tell, it started when it was asked to.
    if (_startAtGiven)
      go(_startAt);
    else if (_cueing.empty())
      go(_startAsked);
    else if (isCued() || clock - _startAsked >= kCueTimeout)
      go(clock + kStartLead);
  } else if (_state != PhPlaybackState::Playing &&
             (!_cueValid || _cuedAt != _time)) {
    cueAt(_time);
  }
  if (_state == PhPlaybackState::Playing && !_starting)
    follow(clock);
  // Started for a moment to come, it is not there yet.
  updateRanges(_state == PhPlaybackState::Playing && !_starting &&
               clock >= _anchorClock);

  if (records()) {
    if (!_moved && _time >= before)
      record(readings);
    if (_moved || _time < before || _state != PhPlaybackState::Playing)
      endTakes();
  }
  applyAnimationTracks(scene);
  if (records())
    watch(scene);
  dispatchActivation();
}

void PhTimelinePlayer::applyAnimationTracks(PhScene *scene) {
  const PhTimeline &tl = _overlay ? *_overlay : activeTimeline();
  for (size_t i = 0; i < tl.tracks().size(); ++i) {
    const std::string &target = tl.tracks()[i].target;
    if (target.empty() || tl.tracks()[i].kind != PhTimelineTrackKind::Animation)
      continue;
    for (const auto &sample : tl.sampleTrack(i, _time)) {
      if (!sample.value.isValid())
        continue;
      // It is somebody else's now.
      if (const auto it = _watched.find(Watched{target, sample.path});
          it != _watched.end() && it->second.touched)
        continue;
      PhAnimationBinding &binding =
          _trackBindings.try_emplace({target, sample.path}, sample.path, target)
              .first->second;
      binding.resolve(scene);
      binding.apply(sample.value);
    }
  }
}

void PhTimelinePlayer::dispatchActivation() {
  for (auto &b : _activationBindings) {
    // Active while any non-muted Activation clip referencing it covers _time.
    bool active = false;
    for (const auto &track : activeTimeline().tracks()) {
      if (track.muted || track.kind != PhTimelineTrackKind::Activation)
        continue;
      for (const auto &clip : track.clips)
        if (clip.reference == b.objectId() && clip.activeAt(_time)) {
          active = true;
          break;
        }
      if (active)
        break;
    }
    b.apply(PhVariant(active));
  }
}

// ── Chasing ─────────────────────────────────────────────────────────────────

void PhTimelinePlayer::setChase(ChaseSource chase, double tolerance) {
  _chase = std::move(chase);
  _chaseTolerance = std::max(tolerance, 1e-3);
  if (!_chase)
    _chaseStatus.clear();
}

void PhTimelinePlayer::chase(double clock) {
  const auto c = _chase();
  if (!c) {
    _chaseStatus = "Waiting for the code.";
    return;
  }
  const double target =
      c->time + (clock - c->clock) * (c->running ? c->speed : 0.0);
  const double dur = duration();
  auto park = [&](double at, const char *why) {
    if (_state == PhPlaybackState::Playing)
      pause();
    if (std::abs(_time - at) > 1e-6) {
      _time = at;
      _cueValid = false;
    }
    _chaseStatus = why;
  };

  if (!c->running || c->speed <= 0.0) {
    park(wrap(target), c->running ? "Parked: the code runs backwards."
                                  : "Parked where the code stopped.");
    return;
  }
  if (target < 0.0) {
    // Before the beginning: started on the moment the code gets there.
    const double until = -target / c->speed;
    if (until > kScheduleAhead) {
      park(0.0, "Waiting for the code to reach the start.");
      return;
    }
    if (_state != PhPlaybackState::Playing)
      playAt(clock + until, 0.0);
    _chaseStatus = "Following the code.";
    return;
  }
  if (!_loop && dur > 0.0 && target >= dur) {
    park(dur, "Past the end: the code is beyond the timeline.");
    _state = PhPlaybackState::Ended;
    return;
  }
  if (std::abs(c->speed - _rate) > 0.01)
    setRate(c->speed);
  _chaseStatus = "Following the code.";
  const double lead = kStartLead;
  if (_state != PhPlaybackState::Playing) {
    playAt(clock + lead, target + lead * c->speed);
    return;
  }
  if (_starting)
    return;
  const double here = timeAt(clock);
  double drift = here - target;
  if (_loop && dur > 0.0)
    drift = std::remainder(drift, dur);
  if (std::abs(drift) > _chaseTolerance)
    playAt(clock + lead, wrap(target + lead * c->speed));
}

// ── Recording ───────────────────────────────────────────────────────────────

double PhTimelinePlayer::duration() const {
  const PhTimeline &timeline = activeTimeline();
  if (records() && !_loop && timeline.duration() <= 0.0 &&
      _state == PhPlaybackState::Playing) {
    double other = 0.0;
    bool any = false;
    for (const PhTimelineTrack &track : timeline.tracks()) {
      any |= track.record;
      if (!track.record)
        for (const PhTimelineClip &clip : track.clips)
          other = std::max(other, clip.start + clip.footprint());
    }
    if (any && other <= 0.0)
      return 0.0;
  }
  return timeline.effectiveDuration();
}

void PhTimelinePlayer::setRecording(bool recording) {
  if (_recording == recording)
    return;
  if (!recording)
    endTakes();
  _watched.clear();
  _recording = recording;
}

std::vector<PhTimelineTake> PhTimelinePlayer::takeRecorded() {
  _overlay.reset();
  return std::exchange(_takes, {});
}

std::vector<double> PhTimelinePlayer::numbersOf(const Watched &key,
                                                const Watch &watch) const {
  const auto binding = _trackBindings.find(key);
  if (binding == _trackBindings.end())
    return {};
  const PhVariant value = binding->second.read();
  if (!value.isValid())
    return {};
  const auto *adapter = PhAnimationAdapterRegistry::find(watch.take.typeName);
  if (!adapter)
    adapter = PhAnimationAdapterRegistry::scalarFallback();
  std::vector<double> numbers(static_cast<size_t>(adapter->channelCount()));
  // A member that is plain data is a list of its numbers.
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    for (size_t i = 0; i < std::min(numbers.size(), list->size()); ++i)
      numbers[i] = (*list)[i].toReal();
    return numbers;
  }
  adapter->decompose(value, numbers);
  return numbers;
}

PhTimelinePlayer::Readings PhTimelinePlayer::readWatched() const {
  Readings readings;
  if (records() && _state == PhPlaybackState::Playing && !_starting)
    for (const auto &[key, watch] : _watched)
      readings[key] = numbersOf(key, watch);
  return readings;
}

void PhTimelinePlayer::record(const Readings &readings) {
  for (auto &[key, watch] : _watched) {
    const auto reading = readings.find(key);
    if (reading == readings.end() || reading->second.empty())
      continue;
    std::vector<double> numbers = reading->second;
    const std::vector<double> &last =
        watch.touched ? watch.take.samples.back().numbers : watch.last.numbers;
    if (last.size() != numbers.size())
      continue;
    if (!watch.touched) {
      bool same = true;
      for (size_t i = 0; i < numbers.size(); ++i)
        same &= std::abs(numbers[i] - last[i]) <=
                1e-6 * std::max(1.0, std::abs(last[i]));
      if (same)
        continue;
      watch.touched = true;
      watch.take.samples = {watch.last};
    }
    // A rotation is the same with all its signs turned: whichever is nearer
    // to the one before.
    if (watch.take.typeName == "Quaternionf" &&
        std::inner_product(numbers.begin(), numbers.end(),
                           watch.take.samples.back().numbers.begin(),
                           0.0) < 0.0)
      for (double &number : numbers)
        number = -number;
    if (_time > watch.take.samples.back().time)
      watch.take.samples.push_back({_time, std::move(numbers)});
  }
}

// What is recorded, and how the timeline has just left each of them.
void PhTimelinePlayer::watch(PhScene *scene) {
  for (auto &[key, watch] : _watched)
    watch.wanted = false;
  for (const PhTimelineTrack &track : activeTimeline().tracks()) {
    if (!track.record || track.muted || track.target.empty() ||
        track.kind != PhTimelineTrackKind::Animation)
      continue;
    for (const PhTimelineClip &clip : track.clips)
      for (const PhAnimationTrack &animated : clip.animation.tracks()) {
        const Watched key{track.target, animated.path()};
        Watch &watch = _watched[key];
        if (std::exchange(watch.wanted, true) || watch.touched)
          continue;
        watch.take = {track.target, animated.path(), animated.typeName(), {}};
        _trackBindings.try_emplace(key, animated.path(), track.target)
            .first->second.resolve(scene);
        watch.last = {_time, numbersOf(key, watch)};
      }
  }
  if (std::ranges::any_of(_watched, [](const auto &each) {
        return !each.second.wanted && each.second.touched;
      }))
    endTakes();
  std::erase_if(_watched, [](const auto &each) { return !each.second.wanted; });
}

void PhTimelinePlayer::endTakes() {
  bool any = false;
  for (auto &[key, watch] : _watched) {
    if (!std::exchange(watch.touched, false))
      continue;
    if (watch.take.samples.size() > 1) {
      _takes.push_back(watch.take);
      any = true;
    }
    watch.take.samples.clear();
    watch.last = {};
  }
  if (any)
    overlayTakes();
}

void PhTimelinePlayer::overlayTakes() {
  _overlay = activeTimeline();
  for (const PhTimelineTake &take : _takes)
    take.writeTo(*_overlay);
}

// ── Markers ─────────────────────────────────────────────────────────────────

void PhTimelinePlayer::fireMarkers(double from, double to) {
  if (to <= from)
    return;
  const double loopLength = _loop ? duration() : 0.0;
  struct Edge {
    double at;
    bool ends;
    const PhTimelineClip *clip;
  };
  std::vector<Edge> edges;
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted || track.kind != PhTimelineTrackKind::Marker)
      continue;
    for (const auto &clip : track.clips) {
      forEachStart(clip, from, to, loopLength, [&](double start) {
        edges.push_back({start, false, &clip});
      });
      if (clip.duration <= 0.0)
        continue;
      PhTimelineClip end;
      end.start = clip.start + clip.duration;
      forEachStart(end, from, to, loopLength,
                   [&](double at) { edges.push_back({at, true, &clip}); });
    }
  }
  // One range is over before the next begins.
  std::stable_sort(edges.begin(), edges.end(),
                   [](const Edge &a, const Edge &b) {
                     return a.at != b.at ? a.at < b.at : a.ends > b.ends;
                   });
  for (const auto &[at, ends, clip] : edges) {
    const Range range{clip->reference, clip->start, clip->duration};
    if (range.duration > 0.0) {
      // Begun again before it ended, it ends first; one that was never begun
      // does not end.
      if (_inside.erase(range) > 0)
        fire(range.name, wrap(at), range.duration, true);
      if (ends)
        continue;
      _inside.insert(range);
    }
    fire(range.name, wrap(at), range.duration, false);
  }
}

void PhTimelinePlayer::updateRanges(bool enters) {
  std::set<Range> there;
  for (const auto &track : activeTimeline().tracks())
    if (!track.muted && track.kind == PhTimelineTrackKind::Marker)
      for (const auto &clip : track.clips)
        if (const Range range{clip.reference, clip.start, clip.duration};
            range.duration > 0.0 && range.holds(_time))
          there.insert(range);
  for (auto it = _inside.begin(); it != _inside.end();) {
    if (there.contains(*it)) {
      ++it;
      continue;
    }
    const Range left = *it;
    it = _inside.erase(it);
    fire(left.name, _time, left.duration, true);
  }
  if (enters)
    for (const Range &range : there)
      if (range.isPast(_time) && _inside.insert(range).second)
        fire(range.name, _time, range.duration, false);
}

void PhTimelinePlayer::endRanges() {
  for (const Range &range : std::exchange(_inside, {}))
    fire(range.name, _time, range.duration, true);
}

void PhTimelinePlayer::fire(const std::string &name, double time,
                            double duration, bool ends) {
  Marker marker;
  marker.sequence = ++_markerSequence;
  marker.name = name;
  marker.time = time;
  marker.duration = duration;
  marker.ends = ends;
  if (!ends) {
    ++_markerCount;
    _lastMarker = name;
  }
  _markers.push_back(marker);
  while (_markers.size() > kMarkersKept)
    _markers.pop_front();
  if (_markerListener)
    _markerListener(marker);
}

std::vector<std::string> PhTimelinePlayer::markersInside() const {
  std::vector<std::string> names;
  for (const Range &range : _inside)
    names.push_back(range.name);
  return names;
}

std::vector<PhTimelinePlayer::Marker>
PhTimelinePlayer::markersSince(uint64_t sequence) const {
  std::vector<Marker> markers;
  for (const auto &marker : _markers)
    if (marker.sequence > sequence)
      markers.push_back(marker);
  return markers;
}

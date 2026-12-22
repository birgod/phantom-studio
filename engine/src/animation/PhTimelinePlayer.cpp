#include "animation/PhTimelinePlayer.hpp"

#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneTransport.hpp"

#include <algorithm>
#include <cmath>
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
// What the clips of Music tracks are taken to name; no object's id.
const std::string kMusic = "\x01music";
} // namespace

void PhTimelinePlayer::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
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
  _time = 0.0;
  _state = PhPlaybackState::Stopped;
}

void PhTimelinePlayer::seek(double seconds) {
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
    // Re-anchored where it is, so the time it has does not jump.
    const double clock = now();
    _anchorTime = wrap(timeAt(clock));
    _anchorClock = clock;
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
  _anchorClock = clock;
  _anchorTime = _time;
  // A marker the playhead starts on is played through.
  _markerFrom = _time - 1e-9;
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

void PhTimelinePlayer::cueAhead(double until) {
  const double loopLength = _loop ? duration() : 0.0;
  auto busy = [&](const std::string &reference) {
    return _pending.contains(reference) ||
           std::find(_engaged.begin(), _engaged.end(), reference) !=
               _engaged.end();
  };
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    forEachStart(clip, _cuedTo, until, loopLength, [&](double) {
      // Still playing an earlier clip: its start will seek, and catch up.
      if (!busy(clip.reference))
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
  const double time = timeAt(clock);
  const double dur = duration();
  if (!_loop && dur > 0.0 && time >= dur) {
    fireMarkers(_markerFrom, dur);
    _time = dur;
    _state = PhPlaybackState::Ended;
    pauseAll();
    _cueValid = false;
    return;
  }
  _time = wrap(std::max(time, _anchorTime));
  fireMarkers(_markerFrom, time);
  _markerFrom = std::max(_markerFrom, time);
  schedule(time + kScheduleAhead);
  cueAhead(time + kCueAhead);
  releaseFinished(time);
}

void PhTimelinePlayer::evaluate(PhScene *scene) {
  resolve(scene);
  const double clock = now();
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

  applyAnimationTracks(scene);
  dispatchActivation();
}

void PhTimelinePlayer::applyAnimationTracks(PhScene *scene) {
  const PhTimeline &tl = activeTimeline();
  for (size_t i = 0; i < tl.tracks().size(); ++i) {
    const std::string &target = tl.tracks()[i].target;
    if (target.empty() || tl.tracks()[i].kind != PhTimelineTrackKind::Animation)
      continue;
    for (const auto &sample : tl.sampleTrack(i, _time)) {
      if (!sample.value.isValid())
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

// ── Markers ─────────────────────────────────────────────────────────────────

void PhTimelinePlayer::fireMarkers(double from, double to) {
  if (to <= from)
    return;
  const double loopLength = _loop ? duration() : 0.0;
  std::vector<std::pair<double, const std::string *>> fired;
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted || track.kind != PhTimelineTrackKind::Marker)
      continue;
    for (const auto &clip : track.clips)
      forEachStart(clip, from, to, loopLength, [&](double start) {
        fired.emplace_back(start, &clip.reference);
      });
  }
  std::stable_sort(
      fired.begin(), fired.end(),
      [](const auto &a, const auto &b) { return a.first < b.first; });
  for (const auto &[start, name] : fired) {
    Marker marker;
    marker.sequence = ++_markerSequence;
    marker.name = *name;
    marker.time = wrap(start);
    _markers.push_back(marker);
    while (_markers.size() > kMarkersKept)
      _markers.pop_front();
    if (_markerListener)
      _markerListener(marker);
  }
}

std::vector<PhTimelinePlayer::Marker>
PhTimelinePlayer::markersSince(uint64_t sequence) const {
  std::vector<Marker> markers;
  for (const auto &marker : _markers)
    if (marker.sequence > sequence)
      markers.push_back(marker);
  return markers;
}

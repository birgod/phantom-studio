#include "animation/PhTimelinePlayer.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "animation/PhPreviewValues.hpp"
#include "core/PhObject.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhAnimationHost.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhScenePlayer.hpp"
#include "scene/PhSceneTransport.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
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
// One that goes round is at its beginning again at the very end: how it ended
// is how it was so long before.
constexpr double kJustBefore = 1e-9;
// What the clips of Music tracks are taken to name; no object's id.
const std::string kMusic = "\x01music";

bool namesPlayer(PhTimelineTrackKind kind) {
  return kind == PhTimelineTrackKind::Media ||
         kind == PhTimelineTrackKind::Audio ||
         kind == PhTimelineTrackKind::Timeline ||
         kind == PhTimelineTrackKind::Scene;
}

PhTimelinePlayer *timelineOf(PhTransport *transport) {
  return dynamic_cast<PhTimelinePlayer *>(transport);
}

PhScenePlayer *sceneOf(PhTransport *transport) {
  return dynamic_cast<PhScenePlayer *>(transport);
}

bool isOfClips(const PhTimelineTrack &track) {
  return !track.muted && !track.target.empty() &&
         track.kind == PhTimelineTrackKind::AnimationClips;
}
} // namespace

void PhTimelinePlayer::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
  _written.reset();
  if (_overlay)
    overlayTakes();
}

void PhTimelinePlayer::setTimelineOverride(
    std::shared_ptr<const PhTimeline> timeline) {
  if (_timelineOverride != timeline)
    _written.reset();
  _timelineOverride = std::move(timeline);
}

void PhTimelinePlayer::syncActivationBindings() {
  // What no clip names any more is left as it is, not inactive for good.
  std::erase_if(_activationBindings, [&](const PhAnimationBinding &binding) {
    return std::ranges::none_of(
        activeTimeline().tracks(), [&](const PhTimelineTrack &track) {
          return !track.muted &&
                 track.kind == PhTimelineTrackKind::Activation &&
                 std::ranges::count(track.clips, binding.objectId(),
                                    &PhTimelineClip::reference) > 0;
        });
  });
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
    if (track.muted || !namesPlayer(track.kind))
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

void PhTimelinePlayer::release() {
  _part.reset();
  _resting = false;
  _idle = false;
}

void PhTimelinePlayer::play() {
  if (_state == PhPlaybackState::Playing)
    return;
  release();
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
  release();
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
  if (!_starting) {
    const double clock = _part ? std::min(now(), _part->until) : now();
    _time = wrap(std::max(timeAt(clock), _anchorTime));
  }
  _part.reset();
  _state = PhPlaybackState::Paused;
  _starting = false;
  pauseAll();
  forEachConducted([this](const PhTimelineClip &clip, PhTransport &t) {
    if (PhScenePlayer *scene = sceneOf(&t); scene && clip.activeAt(_time))
      scene->pauseAtPosition(placeIn(clip, t, _time));
  });
  // Cued again where it stopped, so playing on has nothing to wait for.
  _cueValid = false;
}

void PhTimelinePlayer::stop() {
  pause();
  release();
  endRanges();
  for (const auto &[_, scene] : _scenes)
    scene->stop();
  _time = 0.0;
  _heldAt.reset();
  _state = PhPlaybackState::Stopped;
  _cueValid = false;
}

void PhTimelinePlayer::seek(double seconds) {
  _heldAt.reset();
  if (_state == PhPlaybackState::Playing) {
    pause();
    _time = seconds;
    play();
    return;
  }
  release();
  _time = seconds;
}

void PhTimelinePlayer::cue(double position) {
  pause();
  release();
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
    _rate = rate;
    retimeParts(clock);
  }
  _rate = rate;
}

// ── Conducting ──────────────────────────────────────────────────────────────

void PhTimelinePlayer::resolve(PhScene *scene) {
  syncActivationBindings();
  for (auto &b : _activationBindings)
    b.resolve(scene);

  const auto previous = std::exchange(_transports, {});
  // Closed or not, for joinNewcomers looks at them.
  const auto previousScenes = std::exchange(_scenes, {});
  if (scene)
    for (const auto &track : activeTimeline().tracks()) {
      if (!namesPlayer(track.kind))
        continue;
      for (const auto &clip : track.clips) {
        if (clip.reference.empty() || _pinned.contains(clip.reference))
          continue;
        if (track.kind == PhTimelineTrackKind::Scene) {
          // Two that play each other would start each other for ever.
          const bool playsThis =
              clip.reference == scene->id() ||
              PhSceneBoard::plays(clip.reference, scene->id());
          if (auto player = playsThis
                                ? nullptr
                                : PhSceneBoard::playerOf(clip.reference)) {
            _transports[clip.reference] = player.get();
            _scenes[clip.reference] = std::move(player);
          }
          continue;
        }
        PhTransport *t = phFindTransport(scene, clip.reference);
        PhTimelinePlayer *part = timelineOf(t);
        // ⚠️ Only one of this scene: a part is evaluated here and now, and what
        // it moves in another scene is another thread's.
        if (part && !scene->findObjectById(clip.reference))
          continue;
        if (!t || (!part && track.kind == PhTimelineTrackKind::Timeline) ||
            (part && (part == this || conducts(scene, *part, *this))))
          continue;
        _transports[clip.reference] = t;
      }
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
        _pinned.contains(clip.reference) || clip.reference == kMusic)
      return;
    PhTimelinePlayer *part = timelineOf(&t);
    if (!clip.activeAt(at)) {
      if (part && !isBusy(clip.reference))
        part->rest();
      return;
    }
    if (part) {
      // From where it would be: what it had to say before that is past.
      start(clip, t, clockAt(time), placeIn(clip, t, at));
    } else {
      // The unwrapped moment this pass of the clip began.
      const double began = time - (at - clip.start);
      start(clip, t, clockAt(began), clip.from);
    }
    if (std::find(_engaged.begin(), _engaged.end(), clip.reference) ==
        _engaged.end())
      _engaged.push_back(clip.reference);
  });
}

void PhTimelinePlayer::pauseAll() {
  forEachConducted([](const PhTimelineClip &, PhTransport &t) { t.pause(); });
  _pending.clear();
  _deferred.clear();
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
      if (PhTimelinePlayer *part = timelineOf(&t))
        part->cuePart(clip.localTime(time), true);
      else
        t.cue(placeIn(clip, t, time));
      if (!cued(clip.reference))
        _cueing.push_back(clip.reference);
    }
  });
  _engaged = _cueing; // what the next ones must keep their hands off
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    PhTimelinePlayer *part = timelineOf(&t);
    if (clip.start > time && clip.start <= time + kCueAhead &&
        !cued(clip.reference) && !sharesBusy(clip.reference, t)) {
      if (part)
        part->cuePart(clip.from, false);
      else
        t.cue(clip.from);
      _cueing.push_back(clip.reference);
      _engaged.push_back(clip.reference);
    }
  });
  _engaged.clear();
  // At its end the timeline holds the last picture, and so the scene it is of.
  for (const auto &[reference, scene] : _scenes)
    if (_state != PhPlaybackState::Ended && !cued(reference))
      scene->stop();
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    PhTimelinePlayer *part = timelineOf(&t);
    if (!part)
      return;
    if (cued(clip.reference))
      part->evaluate(_scene); // which cues its players, and shows it
    else
      part->rest();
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
  _deferred.clear();
  _engaged.clear();
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (!clip.activeAt(_time))
      return;
    start(clip, t, clock, placeIn(clip, t, _time));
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
    forEachStart(clip, _scheduledTo, until, loopLength, [&](double begin) {
      if (timelineOf(&t) &&
          (isBusy(clip.reference) || sharesBusy(clip.reference, t)))
        _deferred[clip.reference] = {clip, begin};
      else
        start(clip, t, clockAt(begin), clip.from);
      _pending[clip.reference] = begin;
    });
  });
  // One that ends is told so ahead as well, but where the same player goes on
  // with another clip. What cannot be told is paused as the frame comes.
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    const double length = clip.footprint();
    if (length <= 0.0 || timelineOf(&t) || _pending.contains(clip.reference) ||
        !isBusy(clip.reference) ||
        (loopLength > 0.0 && clip.start + length > loopLength))
      return;
    PhTimelineClip after = clip;
    after.start += length;
    forEachStart(after, _scheduledTo, until, loopLength, [&](double end) {
      // A clip is still there at its very end.
      const double there =
          (loopLength > 0.0 ? std::fmod(end, loopLength) : end) + 1e-6;
      bool goesOn = false;
      forEachConducted([&](const PhTimelineClip &other, PhTransport &) {
        goesOn |= other.reference == clip.reference && other.activeAt(there);
      });
      if (!goesOn)
        t.pauseAt(clockAt(end));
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
      if (isBusy(clip.reference) || sharesBusy(clip.reference, t))
        return;
      if (PhTimelinePlayer *part = timelineOf(&t))
        part->cuePart(clip.from, false);
      else
        t.cue(clip.from);
    });
  });
  _cuedTo = std::max(_cuedTo, until);
}

// Clips that have begun are playing; a player whose clip has ended, with no
// next one handed to it, is paused.
void PhTimelinePlayer::releaseFinished(double time, double clock) {
  // A timeline that is over plays up to its end before anything else begins.
  for (const std::string &reference : _engaged)
    if (PhTimelinePlayer *part = timelineOf(transport(reference));
        part && part->isOver(clock))
      part->evaluate(_scene);
  std::erase_if(_deferred, [&](const auto &each) {
    const auto &[reference, deferred] = each;
    if (deferred.start > time)
      return false;
    if (PhTimelinePlayer *part = timelineOf(transport(reference))) {
      start(deferred.clip, *part, clockAt(deferred.start), deferred.clip.from);
      part->evaluate(_scene);
    }
    return true;
  });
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
    PhTransport *t = transport(reference);
    if (PhTimelinePlayer *part = timelineOf(t))
      part->rest();
    else if (PhScenePlayer *scene = sceneOf(t))
      scene->stop();
    else if (t)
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
  double last = turn ? turn->at - 1e-9 : time + kCueAhead;
  if (_part)
    last = std::min(last, timeAt(_part->until) - 1e-9);
  schedule(std::min(time + kScheduleAhead, last));
  cueAhead(last);
  if (turn && turn->to)
    cueJump(*turn, time);
  releaseFinished(time, clock);
  tellSpans(time);
}

// ⚠️ A scene stopped when its clip is seen to be over is heard a frame or two
// into the next one: it is told ahead.
void PhTimelinePlayer::tellSpans(double time) {
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    PhScenePlayer *scene = sceneOf(&t);
    if (scene && clip.activeAt(_time) && isBusy(clip.reference))
      scene->setSpan(spanOf(clip, clockAt(time - _time + clip.start)));
  });
}

PhScenePlayer::Span PhTimelinePlayer::spanOf(const PhTimelineClip &clip,
                                             double begin) const {
  const double length = clip.footprint();
  return {.begin = begin,
          .end = begin + length / speed(),
          .fadeIn = clip.fadeIn / speed(),
          .fadeOut = clip.fadeOut / speed(),
          // With the timeline's own end.
          .isHeld = !_loop && clip.start + length >= duration()};
}

// ── Stopping and jumping ────────────────────────────────────────────────────

std::optional<PhTimelinePlayer::Turn>
PhTimelinePlayer::nextTurn(double from, double to) const {
  if (_chase || _isLed || (_part && !_part->turns))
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
    if (std::find(goOn.begin(), goOn.end(), &t) != goOn.end())
      return;
    if (PhTimelinePlayer *part = timelineOf(&t))
      part->rest();
    else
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
        sharesBusy(clip.reference, t) ||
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
    if (PhTimelinePlayer *part = timelineOf(&t))
      part->cuePart(clip.localTime(to), false);
    else
      t.cue(placeIn(clip, t, to));
    _jumpCued[clip.reference] = turn.at;
  });
}

// ── Within another timeline ─────────────────────────────────────────────────

// A player goes at a speed of its own while the timeline goes at its, but for
// the tempo they have in common.
double PhTimelinePlayer::placeIn(const PhTimelineClip &clip,
                                 PhTransport &transport, double time) const {
  const double local = clip.localTime(time);
  if (timelineOf(&transport))
    return local;
  return clip.from + (local - clip.from) * transport.speed() / _pace;
}

void PhTimelinePlayer::start(const PhTimelineClip &clip, PhTransport &transport,
                             double clock, double position) {
  PhTimelinePlayer *part = timelineOf(&transport);
  if (PhScenePlayer *scene = sceneOf(&transport)) {
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    scene->playAt(clock, position,
                  spanOf(clip, clock - (position - clip.from) * _pace /
                                           (scale * speed())));
    return;
  }
  if (!part) {
    transport.playAt(clock, position);
    return;
  }
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  const double length = clip.footprint();
  part->playPart(
      {.clock = clock,
       .position = position,
       .rate = speed() * scale,
       .until =
           length > 0.0
               ? clock + (length - (position - clip.from) / scale) / speed()
               : std::numeric_limits<double>::infinity(),
       .turns = !_chase && (!_part || _part->turns)});
}

void PhTimelinePlayer::playPart(const Part &part) {
  playAt(part.clock, wrap(part.position));
  _part = part;
  _resting = true; // it is not there yet
}

void PhTimelinePlayer::cuePart(double position, bool shown) {
  cue(wrap(position));
  passAnew();
  _resting = !shown;
}

void PhTimelinePlayer::rest() {
  if (_idle)
    return;
  pause();
  endRanges();
  _part.reset();
  _resting = true;
  _idle = true;
  _left = true;
  forEachConducted([](const PhTimelineClip &, PhTransport &t) {
    if (PhTimelinePlayer *part = timelineOf(&t))
      part->rest();
  });
}

void PhTimelinePlayer::retime(double rate, double until) {
  if (!_part)
    return;
  const double clock = now();
  if (_state == PhPlaybackState::Playing && !_starting &&
      clock > _anchorClock) {
    _anchorTime = timeAt(clock);
    _anchorClock = clock;
  }
  _part->rate = rate;
  _part->until = until;
  if (_state == PhPlaybackState::Playing && !_starting)
    retimeParts(clock);
}

// The parts being played, at the speed there is now.
void PhTimelinePlayer::retimeParts(double clock) {
  const double time = wrap(timeAt(clock));
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    PhTimelinePlayer *part = timelineOf(&t);
    if (!part || !clip.activeAt(time) ||
        std::find(_engaged.begin(), _engaged.end(), clip.reference) ==
            _engaged.end())
      return;
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    const double length = clip.footprint();
    part->retime(speed() * scale,
                 length > 0.0 ? clock + (clip.start + length - time) / speed()
                              : std::numeric_limits<double>::infinity());
  });
}

void PhTimelinePlayer::collectPlayers(std::set<const void *> &players) const {
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    // There is one musical clock, whoever plays it.
    const void *player =
        clip.reference == kMusic ? static_cast<const void *>(&kMusic) : &t;
    if (!players.insert(player).second)
      return;
    if (const PhTimelinePlayer *part = timelineOf(&t))
      part->collectPlayers(players);
  });
}

bool PhTimelinePlayer::sharesBusy(const std::string &reference,
                                  const PhTransport &transport) const {
  const auto *part = dynamic_cast<const PhTimelinePlayer *>(&transport);
  if (!part)
    return false;
  std::set<const void *> mine;
  part->collectPlayers(mine);
  const auto has = [&](const std::string &other) {
    if (other == reference)
      return false;
    if (other == kMusic)
      return mine.contains(&kMusic);
    PhTransport *t = this->transport(other);
    std::set<const void *> theirs{t};
    if (const PhTimelinePlayer *timeline = timelineOf(t))
      timeline->collectPlayers(theirs);
    return std::ranges::any_of(
        theirs, [&](const void *player) { return mine.contains(player); });
  };
  return std::ranges::any_of(_engaged, has) ||
         std::ranges::any_of(_pending,
                             [&](const auto &each) { return has(each.first); });
}

void PhTimelinePlayer::eachPart(
    std::set<const PhTimelinePlayer *> &seen,
    const std::function<void(PhTimelinePlayer &)> &told) const {
  forEachConducted([&](const PhTimelineClip &, PhTransport &t) {
    PhTimelinePlayer *part = timelineOf(&t);
    if (!part || !seen.insert(part).second)
      return;
    told(*part);
    part->eachPart(seen, told);
  });
}

// What the timelines that have come to rest activated is not active any more,
// but for what one that plays now does.
void PhTimelinePlayer::deactivateLeft(double clock) {
  std::vector<PhTimelinePlayer *> left;
  std::set<std::string> kept;
  std::set<const PhTimelinePlayer *> seen;
  eachPart(seen, [&](PhTimelinePlayer &part) {
    const bool begun = part._part && clock >= part._part->clock;
    const bool was = std::exchange(part._left, false);
    if (part._resting && !begun) {
      if (was)
        left.push_back(&part);
    } else {
      for (const PhAnimationBinding &binding : part._activationBindings)
        kept.insert(binding.objectId());
    }
  });
  for (PhTimelinePlayer *part : left) {
    part->resolve(_scene); // it may not have looked yet
    for (const PhAnimationBinding &binding : part->_activationBindings)
      if (!kept.contains(binding.objectId()))
        write(binding, PhVariant(false));
  }
}

namespace {

bool reaches(PhScene *scene, const PhTimelinePlayer &from,
             const PhTimelinePlayer &to,
             std::set<const PhTimelinePlayer *> &seen) {
  for (const auto &track : from.activeTimeline().tracks()) {
    if (track.muted || !namesPlayer(track.kind))
      continue;
    for (const auto &clip : track.clips) {
      const PhTimelinePlayer *part =
          timelineOf(phFindTransport(scene, clip.reference));
      if (part && (part == &to || (seen.insert(part).second &&
                                   reaches(scene, *part, to, seen))))
        return true;
    }
  }
  return false;
}

} // namespace

bool PhTimelinePlayer::conducts(PhScene *scene,
                                const PhTimelinePlayer &timeline,
                                const PhTimelinePlayer &other) {
  std::set<const PhTimelinePlayer *> seen;
  return reaches(scene, timeline, other, seen);
}

std::vector<std::string> PhTimelinePlayer::scenesPlayed() const {
  std::vector<std::string> scenes;
  for (const auto &track : activeTimeline().tracks())
    if (!track.muted && track.kind == PhTimelineTrackKind::Scene)
      for (const auto &clip : track.clips)
        if (!clip.reference.empty() &&
            std::ranges::find(scenes, clip.reference) == scenes.end())
          scenes.push_back(clip.reference);
  return scenes;
}

std::vector<PhTransportProvider *>
PhTimelinePlayer::providersIn(const PhScene &scene) {
  std::vector<PhTransportProvider *> providers;
  for (PhObject *object : scene.collectObjects())
    if (auto *provider = dynamic_cast<PhTransportProvider *>(object))
      providers.push_back(provider);
  return providers;
}

std::vector<const PhTimelinePlayer *> PhTimelinePlayer::timelinesOf(
    const std::vector<PhTransportProvider *> &providers) {
  std::vector<const PhTimelinePlayer *> timelines;
  for (PhTransportProvider *provider : providers)
    if (const PhTimelinePlayer *timeline = timelineOf(provider->transport()))
      timelines.push_back(timeline);
  return timelines;
}

std::vector<std::string>
PhTimelinePlayer::scenesPlayedIn(const PhScene &scene) {
  std::vector<std::string> scenes;
  for (const PhTimelinePlayer *timeline : timelinesOf(providersIn(scene)))
    std::ranges::move(timeline->scenesPlayed(), std::back_inserter(scenes));
  return scenes;
}

double PhTimelinePlayer::longestIn(const PhScene &scene) {
  double longest = 0.0;
  for (const PhTimelinePlayer *timeline : timelinesOf(providersIn(scene)))
    longest = std::max(longest, timeline->duration());
  return longest;
}

void PhTimelinePlayer::playWithScene() {
  if (const double late = PhShowClock::headStart(); late > 0.0)
    playAt(now() - late, _time);
  else
    play();
  if (!PhShowClock::isDriven())
    return;
  // ⚠️ Driven, a scene makes its step before the one that plays it: told by
  // that one's first step, the scenes it begins with would be a frame late.
  for (const auto &track : activeTimeline().tracks())
    if (!track.muted && track.kind == PhTimelineTrackKind::Scene)
      for (const auto &clip : track.clips)
        if (const auto player = clip.activeAt(_time)
                                    ? PhSceneBoard::playerOf(clip.reference)
                                    : nullptr)
          start(clip, *player, now(), placeIn(clip, *player, _time));
}

bool PhTimelinePlayer::isConducted(PhScene *scene,
                                   const PhTimelinePlayer &timeline) {
  if (!scene)
    return false;
  for (PhObject *object : scene->collectObjects()) {
    auto *provider = dynamic_cast<PhTransportProvider *>(object);
    const PhTimelinePlayer *other =
        provider ? timelineOf(provider->transport()) : nullptr;
    if (other && other != &timeline && conducts(scene, *other, timeline) &&
        !conducts(scene, timeline, *other))
      return true;
  }
  return false;
}

void PhTimelinePlayer::setMusicCount(Count count) {
  _count = std::move(count);
  _looked = 0.0;
}

// As fast as the music is. Where it is by now is by how much of the music there
// has been since the last look, whatever that did meanwhile.
void PhTimelinePlayer::keepPace(double clock) {
  const double tempo = activeTimeline().tempo();
  const bool follows = _count && tempo > 0.0 && !_chase && !_part;
  const double counted = follows ? _count(clock) : 0.0;
  const double pace =
      follows ? std::max((_count(clock + 1.0) - counted) * 60.0 / tempo, 1e-3)
              : 1.0;
  if (std::abs(pace - _pace) > 1e-9) {
    if (_state == PhPlaybackState::Playing && !_starting &&
        clock > _anchorClock) {
      _anchorTime =
          follows && _looked > _anchorClock
              ? timeAt(_looked) + (counted - _counted) * 60.0 / tempo * _rate
              : timeAt(clock);
      _anchorClock = clock;
    }
    _pace = pace;
    if (_state == PhPlaybackState::Playing && !_starting)
      retimeParts(clock);
  }
  _looked = follows ? clock : 0.0;
  _counted = counted;
}

void PhTimelinePlayer::evaluate(PhScene *scene) {
  _scene = scene;
  resolve(scene);
  const double clock = now();
  keepPace(clock);
  _moved = false;
  // As things are before they move on.
  const Readings readings = readWatched();
  const double before = _time;
  const auto lead = _lead ? _lead() : std::nullopt;
  _isLed = lead.has_value();
  if (lead)
    follow(*lead, clock);
  else if (_chase)
    chase(clock);
  // Before the timelines that are not over yet are shown.
  if (!_resting && (_starting || _state != PhPlaybackState::Playing))
    leave(scene, writtenTo(_time), _time, true);
  if (_starting) {
    const auto cued = [this] { return isCued(); };
    if (!_cueValid)
      cueAt(_time);
    // With no player to tell, it started when it was asked to.
    if (_startAtGiven)
      go(_startAt);
    else if (_cueing.empty())
      go(_startAsked);
    else if (PhShowClock::waitUntil("what a timeline plays", cued) && cued())
      go(clock + PhShowClock::lead(kStartLead));
    else if (clock - _startAsked >= kCueTimeout)
      go(clock + PhShowClock::lead(kStartLead));
  } else if (_state != PhPlaybackState::Playing && !_idle &&
             (!_cueValid || _cuedAt != _time)) {
    cueAt(_time);
  }
  if (_state == PhPlaybackState::Playing && !_starting) {
    if (clock >= _anchorClock)
      _resting = false;
    follow(_part ? std::min(clock, _part->until) : clock);
  }
  // Started for a moment to come, it is not there yet.
  updateRanges(_state == PhPlaybackState::Playing && !_starting &&
               clock >= _anchorClock);

  if (records()) {
    if (!_moved && _time >= before)
      record(readings);
    if (_moved || _time < before || _state != PhPlaybackState::Playing)
      endTakes();
  }
  if (_resting) {
    _watched.clear();
  } else {
    applyAnimationTracks(scene);
    if (records())
      watch(scene);
    dispatchActivation();
  }
  if (isOver(clock))
    rest();
  deactivateLeft(clock);
  _scene = nullptr;
}

void PhTimelinePlayer::passAnew() {
  _written.reset();
  std::set<const PhTimelinePlayer *> seen;
  eachPart(seen, [](PhTimelinePlayer &part) { part._left = true; });
}

double PhTimelinePlayer::writtenTo(double time) {
  const double since = _written && *_written <= time
                           ? *_written
                           : -std::numeric_limits<double>::infinity();
  _written = time;
  return since;
}

template <typename F> void PhTimelinePlayer::forEachAnimated(F &&f) const {
  const PhTimeline &timeline = _overlay ? *_overlay : activeTimeline();
  for (size_t i = 0; i < timeline.tracks().size(); ++i)
    if (const PhTimelineTrack &track = timeline.tracks()[i];
        !track.target.empty() && track.kind == PhTimelineTrackKind::Animation)
      f(timeline, i, track.target);
}

void PhTimelinePlayer::put(PhScene *scene, const std::string &target,
                           const PhTimeline::Sample &sample) {
  if (!sample.value.isValid())
    return;
  // It is somebody else's now.
  if (const auto it = _watched.find(Watched{target, sample.path});
      it != _watched.end() && it->second.touched)
    return;
  PhAnimationBinding &binding =
      _trackBindings.try_emplace({target, sample.path}, sample.path, target)
          .first->second;
  binding.resolve(scene);
  write(binding, sample.value);
}

void PhTimelinePlayer::leave(PhScene *scene, double since, double time,
                             bool withParts) {
  std::map<Watched, PhTimeline::Ended> ended;
  forEachAnimated([&](const PhTimeline &timeline, size_t track,
                      const std::string &target) {
    for (auto &sample : timeline.sampleEnded(track, since, time)) {
      const auto [it, isNew] = ended.try_emplace({target, sample.path}, sample);
      if (!isNew && it->second.end <= sample.end)
        it->second = std::move(sample);
    }
  });
  if (!ended.empty())
    forEachAnimated([&](const PhTimeline &timeline, size_t track,
                        const std::string &target) {
      for (const auto &sample : timeline.sampleTrack(track, time))
        ended.erase({target, sample.path});
    });

  // In the order they ended: what is left is what the last of them came to.
  std::multimap<double, std::function<void()>> all;
  for (const auto &[key, sample] : ended)
    all.emplace(sample.end, [&] { put(scene, key.first, sample); });
  if (withParts)
    forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
      PhTimelinePlayer *part = timelineOf(&t);
      const double end = clip.start + clip.footprint();
      if (!part || time < clip.start || clip.activeAt(time) || end <= since)
        return;
      const double local = clip.localTime(end);
      all.emplace(end, [=] {
        part->showLeft(scene,
                       part->wrap(part->_loop ? local - kJustBefore : local));
      });
    });
  // Of an Animation the clip that ended last, if none has it play now. One that
  // plays by itself goes on with that, at once.
  std::map<std::string, double> left;
  for (const PhTimelineTrack &track : activeTimeline().tracks())
    if (isOfClips(track))
      for (const PhTimelineClip &clip : track.clips) {
        const double end = clip.activeAt(time)
                               ? std::numeric_limits<double>::infinity()
                               : clip.start + clip.footprint();
        if (time >= clip.start && end > since)
          left[track.target] = std::max(left[track.target], end);
      }
  for (const auto &[target, end] : left)
    if (const auto *host = PhAnimationHost::of(
            scene ? scene->findObjectById(target) : nullptr);
        host && end <= time)
      all.emplace(end,
                  [=, this, at = host->playing() ? time : end - kJustBefore] {
                    direct(scene, target, at);
                  });
  for (const auto &[_, place] : all)
    place();
}

void PhTimelinePlayer::directClips(PhScene *scene, double time) {
  if (!scene)
    return;
  const bool runs = scene->sceneState() != PhScene::SceneState::Stopped;
  // ⚠️ Not from where it stands before it plays, or an Animation would never do
  // anything of its own.
  if (runs && _state == PhPlaybackState::Stopped && time <= 0.0)
    return;
  std::set<std::string> targets;
  for (const PhTimelineTrack &track : activeTimeline().tracks())
    if (isOfClips(track) && !track.shownAt(time).empty())
      targets.insert(track.target);
  for (const std::string &target : targets) {
    const auto *host = PhAnimationHost::of(scene->findObjectById(target));
    if (host && !(_state == PhPlaybackState::Ended && host->playing()))
      direct(scene, target, time);
  }
}

void PhTimelinePlayer::direct(PhScene *scene, const std::string &target,
                              double time) {
  PhAnimationHost *host = PhAnimationHost::of(scene->findObjectById(target));
  if (!host)
    return;
  std::vector<PhAnimationHost::Directed> played;
  for (const PhTimelineTrack &track : activeTimeline().tracks())
    if (isOfClips(track) && track.target == target)
      for (const auto &[clip, weight] : track.shownAt(time))
        if (auto its = host->findPlayable(clip->reference))
          played.push_back({std::move(its), clip->localTime(time), weight});
  host->direct(played, [this](const PhAnimationBinding &binding,
                              const PhVariant &value) {
    // What is recorded is somebody else's while it is.
    const auto isTouched = [&](const auto &each) {
      return each.second.touched &&
             each.first.first == binding.object()->id() &&
             PhAnimationBinding(each.first.second, {}).property() ==
                 binding.property();
    };
    if (std::ranges::none_of(_watched, isTouched))
      write(binding, value);
  });
}

void PhTimelinePlayer::showLeft(PhScene *scene, double time) {
  resolve(scene);
  leave(scene, -std::numeric_limits<double>::infinity(), time, true);
  forEachConducted([&](const PhTimelineClip &clip, PhTransport &t) {
    if (PhTimelinePlayer *part = timelineOf(&t); part && clip.activeAt(time))
      part->showLeft(scene, part->wrap(clip.localTime(time)));
  });
  directClips(scene, time);
  forEachAnimated(
      [&](const PhTimeline &timeline, size_t track, const std::string &target) {
        for (const auto &sample : timeline.sampleTrack(track, time))
          put(scene, target, sample);
      });
}

void PhTimelinePlayer::applyAnimationTracks(PhScene *scene) {
  // What is played through has been left by those that played it.
  leave(scene, writtenTo(_time), _time, _moved);
  directClips(scene, _time);
  forEachAnimated(
      [&](const PhTimeline &timeline, size_t track, const std::string &target) {
        for (const auto &sample : timeline.sampleTrack(track, _time))
          put(scene, target, sample);
      });
}

void PhTimelinePlayer::write(const PhAnimationBinding &binding,
                             const PhVariant &value) const {
  if (_write)
    _write(binding, value);
  else
    binding.apply(value);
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
    write(b, PhVariant(active));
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
  const double lead = PhShowClock::lead(kStartLead);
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

// ── Following itself elsewhere ──────────────────────────────────────────────

void PhTimelinePlayer::setLead(LeadSource lead) {
  _lead = std::move(lead);
  if (_lead)
    return;
  _isLed = false;
  _drift.reset();
}

PhTimelinePlayer::Lead PhTimelinePlayer::leads() const {
  Lead lead;
  lead.clock = now();
  lead.time = _time;
  lead.speed = speed();
  lead.loop = _loop;
  lead.state = _state;
  if (_state != PhPlaybackState::Playing)
    return lead;
  // Getting its players ready: the others may as well.
  if (_starting)
    lead.state = PhPlaybackState::Paused;
  else
    lead.time = std::max(timeAt(lead.clock), 0.0);
  if (!_starting && lead.clock < _anchorClock)
    lead.time = timeAt(lead.clock);
  return lead;
}

void PhTimelinePlayer::eachPlayer(
    const std::function<void(const PhTransport &)> &told) const {
  std::set<const PhTransport *> seen;
  const auto of = [&](const PhTimelinePlayer &timeline,
                      const auto &self) -> void {
    timeline.forEachConducted([&](const PhTimelineClip &, PhTransport &t) {
      if (!seen.insert(&t).second)
        return;
      told(t);
      if (const PhTimelinePlayer *part = timelineOf(&t))
        self(*part, self);
    });
  };
  of(*this, of);
}

void PhTimelinePlayer::follow(const Lead &lead, double clock) {
  const double elapsed = clock - std::exchange(_ledAt, clock);
  if (_loop != lead.loop)
    setLoop(lead.loop);
  const double dur = duration();
  if (lead.state != PhPlaybackState::Playing) {
    // It gets to its end by itself.
    if (lead.state == PhPlaybackState::Ended &&
        _state == PhPlaybackState::Playing && !_starting && dur > 0.0 &&
        dur - timeAt(clock) < PhDrift::kFarOff)
      return;
    if (_state == PhPlaybackState::Playing)
      pause();
    const double at = std::max(lead.time, 0.0);
    if (std::abs(_time - at) > 1e-6) {
      release();
      _time = at;
      _heldAt.reset();
      _cueValid = false;
    }
    if (_state != lead.state && lead.state == PhPlaybackState::Stopped)
      endRanges();
    _state = lead.state;
    _drift.reset();
    return;
  }

  const double target = lead.time + (clock - lead.clock) * lead.speed;
  if (!_loop && dur > 0.0 && target >= dur) {
    if (_state != PhPlaybackState::Playing) {
      _time = dur;
      _state = PhPlaybackState::Ended;
    }
    return;
  }
  if (std::abs(lead.speed - speed()) > 1e-6)
    setRate(lead.speed / _pace);
  if (_state == PhPlaybackState::Playing) {
    if (_starting)
      return;
    double off = timeAt(clock) - target;
    if (_loop && dur > 0.0)
      off = std::remainder(off, dur);
    // A jump is one at once; what wavers is judged by what it comes to.
    if (std::abs(off) < 4.0 * PhDrift::kFarOff) {
      const double move = _drift.settle(off, elapsed);
      if (!_drift.isFarOff()) {
        if (move != 0.0)
          nudge(move);
        return;
      }
    }
  }
  _drift.reset();
  // Its players need a moment to start in; what it moves itself does not.
  bool plays = false;
  forEachConducted(
      [&](const PhTimelineClip &, PhTransport &) { plays = true; });
  const double wait = std::max(plays ? PhShowClock::lead(kStartLead) : 0.0,
                               -target / lead.speed);
  playAt(clock + wait, wrap(target + wait * lead.speed));
}

void PhTimelinePlayer::nudge(double seconds) {
  if (_state != PhPlaybackState::Playing || _starting)
    return;
  _anchorTime += seconds;
  if (_part)
    _part->until -= seconds / speed();
  for (const std::string &reference : _engaged)
    if (PhTransport *t = transport(reference))
      t->nudge(seconds);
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

bool PhTimelinePlayer::isRecorded(const PhObject &object,
                                  const std::string &property) const {
  if (!records() || _state != PhPlaybackState::Playing)
    return false;
  const auto names = PhPreviewValues::namesOf(object, property);
  return std::ranges::any_of(_watched, [&](const auto &each) {
    const auto &[target, path] = each.first;
    return target == object.id() &&
           std::ranges::find_first_of(
               names, PhPreviewValues::namesOf(
                          object, PhAnimationBinding(path, {}).property())) !=
               names.end();
  });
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
  // A member that is plain data is a list of its numbers.
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    std::vector<double> numbers(static_cast<size_t>(adapter->channelCount()));
    for (size_t i = 0; i < std::min(numbers.size(), list->size()); ++i)
      numbers[i] = (*list)[i].toReal();
    return numbers;
  }
  return adapter->numbersOf(value);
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
    if (last.empty())
      continue;
    if (!watch.touched) {
      // A path may have more points now, or fewer.
      bool same = last.size() == numbers.size();
      for (size_t i = 0; same && i < numbers.size(); ++i)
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

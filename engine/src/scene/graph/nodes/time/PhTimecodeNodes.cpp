#include "scene/graph/nodes/time/PhTimecodeNodes.hpp"

#include "core/PhFrameStamp.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace {

// How the clock moved since the last look: played through (forward, by about
// what its speed allows) or jumped.
struct Movement {
  double from = 0.0;
  double to = 0.0;
  bool first = true;   // nothing to compare with yet
  bool played = false; // ran forward from `from` to `to`
};

class Follower {
public:
  std::optional<Movement> step(const PhTimecodeSensor *sensor) {
    const int64_t now = PhFrameStamp::now();
    const auto at = sensor ? phTimecodeAt(*sensor, now) : std::nullopt;
    if (!at) {
      _has = false;
      return std::nullopt;
    }
    Movement move;
    move.to = at->frames;
    move.from = _has ? _last : at->frames;
    move.first = !_has;
    if (_has) {
      // A graph that stalled for a moment still plays through what it missed;
      // one that stalled for longer cannot tell that from a locate.
      const double dt = std::min((now - _lastNs) * 1e-9, 0.5);
      const double fps = at->frame.timecode.ratio().toFps();
      const double reach =
          3.0 + fps * std::max(std::abs(at->frame.speed), 1.0) * dt * 1.5;
      move.played = move.to >= move.from && move.to - move.from <= reach;
    }
    _has = true;
    _last = move.to;
    _lastNs = now;
    _rate = at->frame.timecode;
    return move;
  }
  // The rate and drop-frame of the last code read, to read labels at.
  const PhTimecode &rate() const { return _rate; }
  void reset() { _has = false; }

private:
  bool _has = false;
  double _last = 0.0;
  int64_t _lastNs = 0;
  PhTimecode _rate;
};

double framesToSeconds(double frames, const PhTimecode &rate) {
  const double fps = rate.ratio().toFps();
  return fps > 0.0 ? frames / fps : 0.0;
}

} // namespace

// ── At Timecode ────────────────────────────────────────────────────────────

struct PhAtTimecodeNode::Impl {
  std::string at = "01:00:00:00";
  int window = 0;
  Follower follower;
  bool armed = false; // before `at`: the next crossing fires
};

PhAtTimecodeNode::PhAtTimecodeNode()
    : PhSensorNode(PhTimecodeSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("At Timecode");
  addOutput("passed", "bool");
  addOutput("remaining", "number");
  addOutput("error", "string");
  addExecOutput("fired");
}

PhAtTimecodeNode::~PhAtTimecodeNode() = default;

const std::string &PhAtTimecodeNode::at() const { return _impl->at; }
void PhAtTimecodeNode::setAt(const std::string &at) {
  if (_impl->at == at)
    return;
  _impl->at = at;
  _impl->follower.reset();
  notifyPropertyChanged("at");
}

int PhAtTimecodeNode::window() const { return _impl->window; }
void PhAtTimecodeNode::setWindow(int frames) {
  frames = std::max(0, frames);
  if (_impl->window == frames)
    return;
  _impl->window = frames;
  notifyPropertyChanged("window");
}

void PhAtTimecodeNode::process() {
  auto sensor = current<PhTimecodeSensor>();
  const auto move = _impl->follower.step(sensor.get());
  auto set = [this](const char *name, PhVariant value) {
    if (auto *port = findOutput(name))
      port->setValue(std::move(value));
  };
  if (!move) {
    set("error", PhVariant(std::string(sensor ? "No code yet."
                                              : "Choose a timecode device.")));
    return;
  }
  const PhTimecode &rate = _impl->follower.rate();
  const PhTimecode target =
      PhTimecode::fromString(_impl->at, rate.rate(), rate.dropFrame());
  if (!target.isValid()) {
    set("error",
        PhVariant("'" + _impl->at + "' is not a timecode at this rate."));
    return;
  }
  set("error", PhVariant(std::string()));
  const double t = static_cast<double>(target.toFrameNumber());
  // A hair under, so a clock read exactly on the frame counts as there.
  const bool there = move->to >= t - 1e-6;
  if (move->first) {
    _impl->armed = !there;
  } else if (_impl->armed && there) {
    _impl->armed = false;
    const bool landed = _impl->window > 0 && move->to <= t + _impl->window;
    if (move->played || landed)
      trigger("fired");
  } else if (!there) {
    _impl->armed = true;
  }
  set("passed", PhVariant(there));
  set("remaining", PhVariant(framesToSeconds(t - move->to, rate)));
}

// ── Timecode Cues ──────────────────────────────────────────────────────────

struct PhTimecodeCuesNode::Impl {
  std::map<std::string, std::string> cues;
  Follower follower;
  int current = -2; // -2: not looked yet, -1: before the first cue
};

PhTimecodeCuesNode::PhTimecodeCuesNode()
    : PhSensorNode(PhTimecodeSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Timecode Cues");
  addOutput("cue", "string");
  addOutput("index", "number");
  addOutput("next", "string");
  addOutput("untilNext", "number");
  addOutput("error", "string");
  addExecOutput("fired");
  addExecOutput("changed");
}

PhTimecodeCuesNode::~PhTimecodeCuesNode() = default;

std::map<std::string, std::string> PhTimecodeCuesNode::cues() const {
  return _impl->cues;
}
void PhTimecodeCuesNode::setCues(
    const std::map<std::string, std::string> &cues) {
  if (_impl->cues == cues)
    return;
  _impl->cues = cues;
  notifyPropertyChanged("cues");
}

void PhTimecodeCuesNode::process() {
  auto sensor = current<PhTimecodeSensor>();
  const auto move = _impl->follower.step(sensor.get());
  auto set = [this](const char *name, PhVariant value) {
    if (auto *port = findOutput(name))
      port->setValue(std::move(value));
  };
  if (!move) {
    set("error", PhVariant(std::string(sensor ? "No code yet."
                                              : "Choose a timecode device.")));
    return;
  }

  // The rows in time order, read at the code's rate.
  const PhTimecode &rate = _impl->follower.rate();
  std::vector<std::pair<double, const std::string *>> list;
  std::string bad;
  for (const auto &[key, name] : _impl->cues) {
    const PhTimecode tc =
        PhTimecode::fromString(key, rate.rate(), rate.dropFrame());
    if (!tc.isValid()) {
      bad += (bad.empty() ? "" : ", ") + key;
      continue;
    }
    list.emplace_back(static_cast<double>(tc.toFrameNumber()), &name);
  }
  std::stable_sort(list.begin(), list.end(), [](const auto &a, const auto &b) {
    return a.first < b.first;
  });
  set("error", PhVariant(bad.empty() ? std::string()
                                     : "Not timecodes at this rate: " + bad));

  int index = -1;
  bool played = false;
  for (size_t i = 0; i < list.size(); ++i) {
    if (list[i].first > move->to + 1e-6)
      break;
    index = static_cast<int>(i);
    played |= move->played && !move->first && list[i].first > move->from + 1e-6;
  }
  set("cue", PhVariant(index >= 0 ? *list[index].second : std::string()));
  set("index", PhVariant(static_cast<double>(index)));
  const size_t next = static_cast<size_t>(index + 1);
  set("next",
      PhVariant(next < list.size() ? *list[next].second : std::string()));
  set("untilNext",
      PhVariant(next < list.size()
                    ? framesToSeconds(list[next].first - move->to, rate)
                    : 0.0));
  if (played)
    trigger("fired");
  if (index != _impl->current) {
    const bool first = _impl->current == -2;
    _impl->current = index;
    if (!first)
      trigger("changed");
  }
}

PH_REGISTRATION {
  PhType<PhAtTimecodeNode>("AtTimecodeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Time")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::Description,
                 "Fires when a timecode plays through a frame.")
      .property(
          "at", [](const PhAtTimecodeNode &n) { return n.at(); },
          [](PhAtTimecodeNode &n, const std::string &v) { n.setAt(v); })
      .meta(PhMeta::Description,
            "The frame, \"01:00:10:00\" (';' before the frames for "
            "drop-frame). Read at the code's rate.")
      .property("window", &PhAtTimecodeNode::window,
                &PhAtTimecodeNode::setWindow)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Frames after it that a locate may land in and still fire. 0: "
            "only playing through it fires.");
  PhType<PhTimecodeCuesNode>("TimecodeCuesNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Time")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::Description,
                 "A cue list on a timecode: which cue the clock is in.")
      .property(
          "cues", [](const PhTimecodeCuesNode &n) { return n.cues(); },
          [](PhTimecodeCuesNode &n,
             const std::map<std::string, std::string> &v) { n.setCues(v); })
      .meta(PhMeta::Description,
            "One row per cue: the timecode it starts at, and its name.");
}

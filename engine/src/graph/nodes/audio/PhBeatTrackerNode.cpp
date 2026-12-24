#include "graph/nodes/audio/PhBeatTrackerNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioListening.hpp"
#include "audio/PhBeatTracker.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {

// Further from where it should be than this, the sound has jumped.
constexpr double kJumped = 0.1; // seconds
// What a block on a wire comes late by differs from one to the next: this much
// of it is taken over.
constexpr double kEven = 0.05;

PhAudioServer *mix() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

} // namespace

struct PhBeatTrackerNode::Impl {
  // Long enough for a frame that hung: what is missed puts the beat off.
  PhAudioListening sound{2.0};
  PhBeatTracker beats;
  double slowest = 75.0;
  double fastest = 150.0;
  double ahead = 0.0;
  bool leads = false;

  double time = 0.0; // of the graph
  // What there is from that to the moment of the sound that is heard.
  double lag = 0.0;
  bool hears = false;

  double last = 0.0; // the beat that was told of last
  uint64_t pulse = 0;
  uint64_t seenTap = 0;
  uint64_t seenReset = 0;

  bool had = false;     // it had a beat the time before
  bool leading = false; // the music
  bool started = false; // which was still before this led it

  void forget() {
    beats.reset();
    hears = false;
    last = 0.0;
  }

  // More of the sound has come.
  void place() {
    double heard = beats.seconds();
    const PhAudioServer *server = mix();
    if (const auto end = sound.endFrame(); end && server) {
      const double to =
          server->mixTime() - static_cast<double>(*end) / sound.sampleRate();
      if (std::abs(to) < 1.0)
        heard += to;
    }
    const double now = heard - time;
    lag = !hears || std::abs(now - lag) > kJumped ? now
                                                  : std::lerp(lag, now, kEven);
    hears = true;
  }

  // The music goes along: it has the nearest beat to its own where this one is,
  // so that its bars stay where they are.
  void lead(double moment) {
    PhAudioServer *server = mix();
    if (!server)
      return;
    PhMusicalClock &clock = server->music();
    const bool finds = beats.found() && !had;
    if (!leads || (!beats.found() && had)) {
      if (std::exchange(leading, false) && clock.isPlaying())
        clock.setTempo(beats.tempo() * 4.0 / clock.beatUnit());
      return;
    }
    if (!beats.found())
      return;
    if (!clock.isPlaying()) {
      // Somebody stopped it: it stays so until there is another beat.
      if (!finds) {
        leading = false;
        return;
      }
      started = true;
    }
    leading = true;
    const double quarters = 4.0 / clock.beatUnit();
    const double now = server->mixTime();
    const double at = clock.positionAt(now) / quarters;
    const double beat = beats.beatAt(moment);
    double to = beat + std::round(at - beat);
    if (to < 0.0)
      to += 1.0;
    clock.follow(to * quarters, now, beats.tempo() * quarters);
  }
};

PhBeatTrackerNode::PhBeatTrackerNode() : _impl(std::make_unique<Impl>()) {
  setName("Beat Tracker");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addSignalInput("signal");
  addExecInput("tap");
  addExecInput("reset");
  addExecOutput("beat");
  addOutput("found", "bool");
  addOutput("tempo", "number");
  addOutput("phase", "number");
  addOutput("confidence", "number");
}

PhBeatTrackerNode::~PhBeatTrackerNode() = default;

double PhBeatTrackerNode::slowest() const { return _impl->slowest; }
void PhBeatTrackerNode::setSlowest(double tempo) {
  if (!std::isfinite(tempo))
    return;
  tempo = std::clamp(tempo, PhBeatTracker::kSlowest, PhBeatTracker::kFastest);
  if (_impl->slowest == tempo)
    return;
  _impl->slowest = tempo;
  notifyPropertyChanged("slowest");
}

double PhBeatTrackerNode::fastest() const { return _impl->fastest; }
void PhBeatTrackerNode::setFastest(double tempo) {
  if (!std::isfinite(tempo))
    return;
  tempo = std::clamp(tempo, PhBeatTracker::kSlowest, PhBeatTracker::kFastest);
  if (_impl->fastest == tempo)
    return;
  _impl->fastest = tempo;
  notifyPropertyChanged("fastest");
}

double PhBeatTrackerNode::ahead() const { return _impl->ahead; }
void PhBeatTrackerNode::setAhead(double seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, -1.0, 1.0);
  if (_impl->ahead == seconds)
    return;
  _impl->ahead = seconds;
  notifyPropertyChanged("ahead");
}

bool PhBeatTrackerNode::leads() const { return _impl->leads; }
void PhBeatTrackerNode::setLeads(bool leads) {
  if (_impl->leads == leads)
    return;
  _impl->leads = leads;
  // One it has already is as good as one it finds.
  if (leads)
    _impl->had = false;
  notifyPropertyChanged("leads");
}

bool PhBeatTrackerNode::isListener() const {
  return wiredInto("signal") != nullptr;
}

void PhBeatTrackerNode::process() {
  Impl &s = *_impl;
  const auto [slowest, fastest] = std::minmax(s.slowest, s.fastest);
  s.beats.setRange(slowest, fastest);
  const auto pulsed = [&](const char *pin, uint64_t &seen) {
    const uint64_t revision = findInput(pin)->revision();
    return std::exchange(seen, revision) != revision;
  };
  if (pulsed("reset", s.seenReset))
    s.forget();
  if (s.sound.listen(findInput("audio")->value(), isListener())) {
    if (s.sound.fresh() == 0) {
      s.forget();
    } else {
      s.beats.listen(s.sound.mono(s.sound.fresh()), s.sound.sampleRate());
      s.place();
    }
  }

  const double moment = s.time + s.lag;
  if (pulsed("tap", s.seenTap) && s.hears)
    s.beats.tap(moment);
  const bool found = s.beats.found();
  if (found) {
    const double at = s.beats.beatAt(moment + s.ahead);
    const double beat = std::floor(at);
    // The first is one that is on its way. After that each is told of once,
    // also when it turns out to be a little later than it was. Much earlier,
    // and they are counted anew.
    const bool first = !s.had && s.last == 0.0;
    const bool next = beat > s.last || beat < s.last - 1.0;
    if (first || next)
      s.last = beat;
    if (next && !first) {
      findOutput("beat")->setValue(++s.pulse);
    }
    findOutput("tempo")->setValue(s.beats.tempo());
    findOutput("phase")->setValue(at - beat);
  }
  findOutput("found")->setValue(found);
  findOutput("confidence")->setValue(s.beats.confidence());
  s.lead(moment);
  s.had = found;
}

std::unique_ptr<PhAudioProcessor>
PhBeatTrackerNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return _impl->sound.createProcessor(setup);
}

void PhBeatTrackerNode::onStart() {
  Impl &s = *_impl;
  s.sound.start();
  s.forget();
  s.time = 0.0;
  s.seenTap = findInput("tap")->revision();
  s.seenReset = findInput("reset")->revision();
  s.had = false;
  s.leading = false;
  s.started = false;
}

void PhBeatTrackerNode::onStop() {
  if (auto *server = mix(); server && _impl->started)
    server->music().stop();
  _impl->leading = false;
  _impl->started = false;
}

void PhBeatTrackerNode::onUpdate(double deltaTime) {
  _impl->sound.pass(deltaTime);
  _impl->time += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhBeatTrackerNode>("BeatTrackerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Finds the beat of music: its tempo, a pulse on each beat, and "
                "how far into it the music is, 0 to 1. It takes some seconds "
                "to find, and as long after another song begins. Where it has "
                "the offbeat, tap once on the beat. Speech may seem to have "
                "one, too.")
      .property("slowest", &PhBeatTrackerNode::slowest,
                &PhBeatTrackerNode::setSlowest)
      .meta(PhMeta::Min, PhBeatTracker::kSlowest)
      .meta(PhMeta::Max, PhBeatTracker::kFastest)
      .meta(PhMeta::Description,
            "The slowest it may be, in beats a minute. Music can be counted at "
            "half and at twice its tempo, too: the one between the slowest and "
            "the fastest is meant.")
      .property("fastest", &PhBeatTrackerNode::fastest,
                &PhBeatTrackerNode::setFastest)
      .meta(PhMeta::Min, PhBeatTracker::kSlowest)
      .meta(PhMeta::Max, PhBeatTracker::kFastest)
      .meta(PhMeta::Description,
            "The fastest it may be: best twice the slowest. 100 to 200 is for "
            "drum and bass.")
      .property("ahead", &PhBeatTrackerNode::ahead,
                &PhBeatTrackerNode::setAhead)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "How long before a beat it tells of it, to make up for a "
            "microphone, a lamp or a projector that is late.")
      .property("leads", &PhBeatTrackerNode::leads,
                &PhBeatTrackerNode::setLeads)
      .meta(PhMeta::Description,
            "The musical clock goes along with it, and starts with it. Which "
            "beat is the first of a bar it cannot hear: a pulse at Clock "
            "Control's rewind on that one says so.");
}

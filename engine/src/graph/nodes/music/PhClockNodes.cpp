#include "graph/nodes/music/PhClockNodes.hpp"

#include "PhEngine.hpp"
#include "audio/PhBeatWait.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhMusicalText.hpp"
#include "audio/PhTapTempo.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhShowClock.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTransportControl.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

PhMusicalClock *music() {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  return server ? &server->music() : nullptr;
}

// On the clock it is the tempo of, once that runs.
double tapTime() {
  const auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  return server && server->isOpened()
             ? server->mixTime()
             : static_cast<double>(PhShowClock::now()) * 1e-9;
}

// In seconds, at the tempo the clock has.
double secondsOf(const PhMusicalLength &length, const PhMusicalClock &clock) {
  switch (length.unit) {
  case PhMusicalLength::Unit::Seconds:
    return length.amount;
  case PhMusicalLength::Unit::Bars:
    return length.amount * 4.0 * clock.beatsPerBar() / clock.beatUnit() * 60.0 /
           clock.tempo();
  case PhMusicalLength::Unit::Quarters:
    break;
  }
  return length.amount * 60.0 / clock.tempo();
}

} // namespace

struct PhClockControlNode::Impl {
  double tempo = 120.0;
  int beats = 4;
  int unit = 4;
  int root = 0;
  PhMusicalScale scale = PhMusicalScale::Chromatic;
  bool playOnStart = true;
  bool running = false; // the graph
  bool began = false;   // it was this that set it playing
  uint64_t seenPlay = 0;
  uint64_t seenStop = 0;
  uint64_t seenRewind = 0;
  uint64_t seenTap = 0;
  PhTapTempo taps;
  std::string quantize;
  PhBeatWait wait;
  bool stops = false; // on the line it waits for
  bool rewinds = false;
  bool rewindsStopped = false; // once it has stopped there

  void lead() const {
    if (PhMusicalClock *clock = running ? music() : nullptr) {
      clock->setTempo(tempo);
      clock->setTimeSignature(beats, unit);
      clock->setKey(root, scale);
    }
  }
};

PhClockControlNode::PhClockControlNode() : _impl(std::make_unique<Impl>()) {
  setName("Clock Control");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("play");
  addExecInput("stop");
  addExecInput("rewind");
  addExecInput("tap");
}

PhClockControlNode::~PhClockControlNode() = default;

double PhClockControlNode::tempo() const { return _impl->tempo; }
void PhClockControlNode::setTempo(double tempo) {
  if (!std::isfinite(tempo))
    return;
  tempo = std::clamp(tempo, PhMusicalClock::kSlowest, PhMusicalClock::kFastest);
  if (_impl->tempo == tempo)
    return;
  _impl->tempo = tempo;
  _impl->lead();
  notifyPropertyChanged("tempo");
}

int PhClockControlNode::beatsPerBar() const { return _impl->beats; }
void PhClockControlNode::setBeatsPerBar(int beats) {
  beats = std::clamp(beats, 1, 64);
  if (_impl->beats == beats)
    return;
  _impl->beats = beats;
  _impl->lead();
  notifyPropertyChanged("beatsPerBar");
}

int PhClockControlNode::beatUnit() const { return _impl->unit; }
void PhClockControlNode::setBeatUnit(int unit) {
  unit = std::clamp(unit, 1, 64);
  if (_impl->unit == unit)
    return;
  _impl->unit = unit;
  _impl->lead();
  notifyPropertyChanged("beatUnit");
}

int PhClockControlNode::root() const { return _impl->root; }
void PhClockControlNode::setRoot(int root) {
  root = std::clamp(root, 0, 11);
  if (_impl->root == root)
    return;
  _impl->root = root;
  _impl->lead();
  notifyPropertyChanged("root");
}

PhMusicalScale PhClockControlNode::scale() const { return _impl->scale; }
void PhClockControlNode::setScale(PhMusicalScale scale) {
  // It is this that says what the music's is.
  if (scale == PhMusicalScale::Music)
    scale = PhMusicalScale::Chromatic;
  if (_impl->scale == scale)
    return;
  _impl->scale = scale;
  _impl->lead();
  notifyPropertyChanged("scale");
}

bool PhClockControlNode::playOnStart() const { return _impl->playOnStart; }
void PhClockControlNode::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

const std::string &PhClockControlNode::quantize() const {
  return _impl->quantize;
}
void PhClockControlNode::setQuantize(const std::string &quantize) {
  if (_impl->quantize == quantize)
    return;
  _impl->quantize = quantize;
  notifyPropertyChanged("quantize");
}
std::string PhClockControlNode::quantizeOptions() const {
  return PhGraphTransportControl::quantizeOptions();
}

void PhClockControlNode::onStart() {
  _impl->wait.end();
  _impl->rewindsStopped = false;
  _impl->seenPlay = findInput("play")->revision();
  _impl->seenStop = findInput("stop")->revision();
  _impl->seenRewind = findInput("rewind")->revision();
  _impl->seenTap = findInput("tap")->revision();
  _impl->taps.reset();
  _impl->running = true;
  _impl->began = false;
  _impl->lead();
  if (PhMusicalClock *clock = _impl->playOnStart ? music() : nullptr;
      clock && !clock->isPlaying()) {
    clock->seek(0.0);
    clock->play();
    _impl->began = true;
  }
}

// What set it playing stops it: the next time begins at the beginning.
void PhClockControlNode::onStop() {
  _impl->running = false;
  if (PhMusicalClock *clock = _impl->began ? music() : nullptr)
    clock->stop();
  _impl->began = false;
}

void PhClockControlNode::process() {
  PhMusicalClock *clock = music();
  if (!clock)
    return;
  const auto pulsed = [&](const char *pin, uint64_t &seen) {
    const uint64_t revision = findInput(pin)->revision();
    return std::exchange(seen, revision) != revision;
  };
  const auto every = clock->isPlaying()
                         ? PhMusicalLength::parse(_impl->quantize)
                         : std::nullopt;
  const bool stops = pulsed("stop", _impl->seenStop);
  const bool rewinds = pulsed("rewind", _impl->seenRewind);
  const bool plays = pulsed("play", _impl->seenPlay);
  if (plays || stops || rewinds) {
    _impl->wait.end();
    _impl->rewindsStopped = false;
  }
  if (stops && !every)
    clock->stop();
  if (pulsed("tap", _impl->seenTap))
    if (const auto beats = _impl->taps.tap(tapTime()))
      setTempo(*beats * 4.0 / _impl->unit);
  if (rewinds && !every)
    clock->seek(0.0);
  // One stopped and played at once goes on.
  if (every && (rewinds || (stops && !plays))) {
    _impl->stops = stops && !plays;
    _impl->rewinds = rewinds;
    _impl->wait.begin(*every);
  }
  if (plays) {
    clock->play(graph() ? graph()->startMoment() : -1.0);
    _impl->began = true;
  }
  const auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (const auto line = _impl->wait.due(*clock, server->mixTime(),
                                        PhShowClock::lead(PhBeatWait::kReach),
                                        PhGraph::kStartLead)) {
    if (_impl->stops) {
      clock->stopAt(*line);
      _impl->rewindsStopped = _impl->rewinds;
    } else if (clock->isPlaying()) {
      clock->playAt(0.0, *line);
    } else {
      clock->seek(0.0);
    }
  }
  if (_impl->rewindsStopped && !clock->isPlaying()) {
    _impl->rewindsStopped = false;
    clock->seek(0.0);
  }
}

struct PhClockNode::Impl {
  std::string every = "1/4";
  PhMusicalLength length;
  int64_t tick = -1; // the last that fired; -1 for none
  int bar = 0;
  uint64_t ticks = 0;
  uint64_t bars = 0;
};

PhClockNode::PhClockNode() : _impl(std::make_unique<Impl>()) {
  setName("Clock");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecOutput("ticked");
  addExecOutput("barBegan");
  addOutput("playing", "bool");
  addOutput("tempo", "number");
  addOutput("bar", "number");
  addOutput("beat", "number");
  addOutput("phase", "number");
  addOutput("position", "number");
}

PhClockNode::~PhClockNode() = default;

const std::string &PhClockNode::every() const { return _impl->every; }
void PhClockNode::setEvery(const std::string &every) {
  if (_impl->every == every)
    return;
  _impl->every = every;
  if (const auto length = PhMusicalLength::parse(every))
    _impl->length = *length;
  notifyPropertyChanged("every");
}
std::string PhClockNode::everyOptions() const {
  return PhMusicalLength::options();
}

void PhClockNode::onStart() {
  _impl->tick = -1;
  _impl->bar = 0;
}

void PhClockNode::process() {
  const PhMusicalClock *clock = music();
  if (!clock)
    return;
  const double position = clock->position();
  const PhMusicalClock::Place place = clock->place(position);
  const bool playing = clock->isPlaying();
  findOutput("playing")->setValue(playing);
  findOutput("tempo")->setValue(clock->tempo());
  findOutput("bar")->setValue(static_cast<double>(place.bar));
  findOutput("beat")->setValue(static_cast<double>(place.beat));
  findOutput("phase")->setValue(place.phase);
  findOutput("position")->setValue(position);
  if (!playing) {
    _impl->tick = -1;
    _impl->bar = 0;
    return;
  }
  const double step = secondsOf(_impl->length, *clock) * clock->tempo() / 60.0;
  const auto tick = static_cast<int64_t>(std::floor(position / step + 1e-9));
  if (tick != std::exchange(_impl->tick, tick))
    findOutput("ticked")->setValue(++_impl->ticks);
  if (place.bar != std::exchange(_impl->bar, place.bar))
    findOutput("barBegan")->setValue(++_impl->bars);
}

PhNoteDurationNode::PhNoteDurationNode() {
  setName("Note Duration");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("seconds", "number");
  addOutput("hertz", "number");
}

void PhNoteDurationNode::setLength(const std::string &length) {
  if (_length == length)
    return;
  _length = length;
  notifyPropertyChanged("length");
}
std::string PhNoteDurationNode::lengthOptions() const {
  return PhMusicalLength::options();
}

void PhNoteDurationNode::process() {
  const PhMusicalClock *clock = music();
  const auto length = PhMusicalLength::parse(_length);
  if (!clock || !length)
    return;
  const double seconds = secondsOf(*length, *clock);
  findOutput("seconds")->setValue(seconds);
  findOutput("hertz")->setValue(1.0 / seconds);
}

PH_REGISTRATION {
  PhType<PhClockControlNode>("ClockControlNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Leads the musical clock: its tempo, its bars, and when it "
                "plays. There is one clock for everything. Pulses at tap set "
                "the tempo, one a beat.")
      .property("tempo", &PhClockControlNode::tempo,
                &PhClockControlNode::setTempo)
      .meta(PhMeta::Description, "Quarter notes a minute.")
      .meta(PhMeta::Min, PhMusicalClock::kSlowest)
      .meta(PhMeta::Max, PhMusicalClock::kFastest)
      .property("beatsPerBar", &PhClockControlNode::beatsPerBar,
                &PhClockControlNode::setBeatsPerBar)
      .meta(PhMeta::Description, "The upper number of the time signature.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .property("beatUnit", &PhClockControlNode::beatUnit,
                &PhClockControlNode::setBeatUnit)
      .meta(PhMeta::Description,
            "The lower one: 4 is a quarter note, 8 an eighth.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .property("scale", &PhClockControlNode::scale,
                &PhClockControlNode::setScale)
      .meta(PhMeta::Description,
            "What the music is in, for a Transpose and a Pitch Correction "
            "whose scale is Music. Chromatic is every note.")
      .property("root", &PhClockControlNode::root, &PhClockControlNode::setRoot)
      .meta(PhMeta::Description, "What the scale begins on: 0 is C, 11 is B.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 11)
      .property("playOnStart", &PhClockControlNode::playOnStart,
                &PhClockControlNode::setPlayOnStart)
      .meta(PhMeta::Description,
            "Begins from the first bar when the graph starts, and stops with "
            "it.")
      .method("quantizeOptions", &PhClockControlNode::quantizeOptions)
      .property("quantize", &PhClockControlNode::quantize,
                &PhClockControlNode::setQuantize)
      .meta(PhMeta::OptionsMethod, "quantizeOptions")
      .meta(PhMeta::Description,
            "Stops and rewinds on the next such line of the music. Empty is "
            "at once.");

  PhType<PhClockNode>("ClockNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Where the music is: its bar, its beat and how far into it, "
                "with a pulse every step.")
      .method("everyOptions", &PhClockNode::everyOptions)
      .property("every", &PhClockNode::every, &PhClockNode::setEvery)
      .meta(PhMeta::OptionsMethod, "everyOptions")
      .meta(PhMeta::Description, "How often it ticks: 1/4, 1/8t, 1 bar.");

  PhType<PhNoteDurationNode>("NoteDurationNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A length of the music in seconds, for a Timer, a Delay Line "
                "or a Tween to follow the tempo.")
      .method("lengthOptions", &PhNoteDurationNode::lengthOptions)
      .property("length", &PhNoteDurationNode::length,
                &PhNoteDurationNode::setLength)
      .meta(PhMeta::OptionsMethod, "lengthOptions")
      .meta(PhMeta::Description, "Which: 1/8, 1/4., 2 bars.");
}

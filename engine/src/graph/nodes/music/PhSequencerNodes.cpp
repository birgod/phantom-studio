#include "graph/nodes/music/PhSequencerNodes.hpp"

#include "audio/PhMusicalText.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace {

constexpr size_t kOwn = PhRhythmNode::kOwn;

int wholeParameter(const PhAudioProcessBlock &block, size_t index) {
  return static_cast<int>(std::lround(phParameter(block, index)));
}

// The remainder that is never below 0.
int64_t wrapped(int64_t value, int64_t size) {
  return ((value % size) + size) % size;
}

class MetronomeProcessor : public PhRhythmProcessor {
protected:
  void onStep(const PhAudioProcessBlock &block, int64_t line, int offset,
              PhAudioEventList &out) override {
    const double bars =
        static_cast<double>(line) * step() / std::max(1e-6, transport().bar);
    const bool isBar = std::abs(bars - std::round(bars)) < 1e-6;
    play(offset, wholeParameter(block, isBar ? kOwn + 1 : kOwn),
         isBar ? 1.0f : phParameter(block, kOwn + 2), out);
  }
};

class StepProcessor : public PhRhythmProcessor {
private:
  std::vector<PhMusicalStep> _steps;
  std::shared_ptr<std::atomic<int>> _shown;
  PhAudioDice _dice;

public:
  StepProcessor(std::vector<PhMusicalStep> steps,
                std::shared_ptr<std::atomic<int>> shown)
      : _steps(std::move(steps)), _shown(std::move(shown)) {}

  void takeOver(PhAudioProcessor &previous) override {
    PhRhythmProcessor::takeOver(previous);
    if (const auto *from = dynamic_cast<StepProcessor *>(&previous))
      _dice = from->_dice;
  }

protected:
  void onBlock(const PhAudioProcessBlock &, bool) override {
    if (!transport().playing || _steps.empty())
      _shown->store(-1, std::memory_order_relaxed);
  }
  void onStep(const PhAudioProcessBlock &block, int64_t line, int offset,
              PhAudioEventList &out) override {
    if (_steps.empty())
      return;
    const auto at =
        static_cast<size_t>(wrapped(line, static_cast<int64_t>(_steps.size())));
    _shown->store(static_cast<int>(at), std::memory_order_relaxed);
    const PhMusicalStep &step = _steps[at];
    if (step.notes.empty() ||
        (step.chance < 1.0f && _dice.roll() >= step.chance))
      return;
    for (const int note : step.notes)
      play(offset, note + wholeParameter(block, kOwn), step.velocity, out,
           step.steps);
  }
};

class EuclideanProcessor : public PhRhythmProcessor {
private:
  PhAudioDice _dice;

public:
  void takeOver(PhAudioProcessor &previous) override {
    PhRhythmProcessor::takeOver(previous);
    if (const auto *from = dynamic_cast<EuclideanProcessor *>(&previous))
      _dice = from->_dice;
  }

protected:
  void onStep(const PhAudioProcessBlock &block, int64_t line, int offset,
              PhAudioEventList &out) override {
    const int steps = std::max(1, wholeParameter(block, kOwn));
    const int hits = std::clamp(wholeParameter(block, kOwn + 1), 0, steps);
    const int64_t at = wrapped(line - wholeParameter(block, kOwn + 2), steps);
    // A hit wherever the line from none to all of them passes a whole one.
    if (at * hits % steps >= hits)
      return;
    if (const float chance = phParameter(block, kOwn + 5);
        chance < 1.0f && _dice.roll() >= chance)
      return;
    play(offset, wholeParameter(block, kOwn + 3), phParameter(block, kOwn + 4),
         out);
  }
};

class ArpeggioProcessor : public PhRhythmProcessor {
private:
  struct Held {
    uint32_t note = 0;
    int number = 0;
    float velocity = 0.0f;
  };
  std::array<Held, 32> _held; // as they were played
  size_t _count = 0;
  size_t _read = 0; // how many of the block's events have been
  int64_t _turn = 0;
  PhAudioDice _dice;

  void take(const PhAudioEvent &event) {
    if (event.type == PhAudioEventType::Silence) {
      _count = 0;
    } else if (event.type == PhAudioEventType::NoteOff) {
      const auto end = _held.begin() + static_cast<std::ptrdiff_t>(_count);
      _count = static_cast<size_t>(
          std::remove_if(_held.begin(), end,
                         [&](const Held &h) { return h.note == event.note; }) -
          _held.begin());
    } else if (event.type == PhAudioEventType::NoteOn &&
               _count < _held.size()) {
      if (_count == 0)
        _turn = 0;
      _held[_count++] = {event.note, event.number, event.value};
    }
  }
  void takeUpTo(const PhAudioProcessBlock &block, int offset) {
    const PhAudioEventList &events = block.eventsIn();
    while (_read < events.size() && events[_read].offset <= offset)
      take(events[_read++]);
  }

public:
  void takeOver(PhAudioProcessor &previous) override {
    PhRhythmProcessor::takeOver(previous);
    if (const auto *from = dynamic_cast<ArpeggioProcessor *>(&previous)) {
      _held = from->_held;
      _count = from->_count;
      _turn = from->_turn;
      _dice = from->_dice;
    }
  }
  void process(const PhAudioProcessBlock &block) override {
    _read = 0;
    PhRhythmProcessor::process(block);
    takeUpTo(block, block.frames);
  }

protected:
  void onStep(const PhAudioProcessBlock &block, int64_t, int offset,
              PhAudioEventList &out) override {
    takeUpTo(block, offset);
    if (_count == 0)
      return;
    const auto order =
        static_cast<PhArpeggioOrder>(wholeParameter(block, kOwn));
    const int octaves = std::max(1, wholeParameter(block, kOwn + 1));
    std::array<Held, 32> notes = _held;
    const auto end = notes.begin() + static_cast<std::ptrdiff_t>(_count);
    if (order != PhArpeggioOrder::AsPlayed)
      std::sort(notes.begin(), end, [](const Held &a, const Held &b) {
        return a.number != b.number ? a.number < b.number : a.note < b.note;
      });
    const auto playAt = [&](int64_t place) {
      const Held &held = notes[static_cast<size_t>(place) % _count];
      const auto octave =
          static_cast<int>(place / static_cast<int64_t>(_count));
      if (held.number + 12 * octave <= 127)
        play(offset, held.number + 12 * octave, held.velocity, out);
    };
    if (order == PhArpeggioOrder::Chord) {
      const auto octave = wrapped(_turn, octaves);
      for (size_t i = 0; i < _count; ++i)
        playAt(octave * static_cast<int64_t>(_count) + static_cast<int64_t>(i));
      ++_turn;
      return;
    }

    const int64_t places = static_cast<int64_t>(_count) * octaves;
    int64_t place = wrapped(_turn, places);
    switch (order) {
    case PhArpeggioOrder::Down:
      place = places - 1 - place;
      break;
    case PhArpeggioOrder::UpDown:
      // The top and the bottom once each.
      if (places > 1) {
        place = wrapped(_turn, 2 * places - 2);
        if (place >= places)
          place = 2 * places - 2 - place;
      }
      break;
    case PhArpeggioOrder::Random:
      place = static_cast<int64_t>(_dice.roll() * static_cast<float>(places));
      break;
    default:
      break;
    }
    playAt(place);
    ++_turn;
  }
};

} // namespace

PhMetronomeNode::PhMetronomeNode()
    : PhRhythmNode("Metronome", "1/4", {76.0f, 84.0f, 0.6f}) {
  addEventOutput("notes");
}

std::unique_ptr<PhAudioProcessor>
PhMetronomeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<MetronomeProcessor>();
}

struct PhStepSequencerNode::Impl {
  explicit Impl(PhStepSequencerNode *node) : status(node) {}

  std::string text = "C4 . E4 . G4 . E4 .";
  std::string heard; // the last text that could be read
  std::vector<PhMusicalStep> steps;
  std::shared_ptr<std::atomic<int>> shown =
      std::make_shared<std::atomic<int>>(-1);
  PhStatus status;

  void read() {
    std::string why;
    auto read = phParseSteps(text, &why);
    if (!read) {
      status.error(why);
      return;
    }
    steps = std::move(*read);
    heard = text;
    status.ok("Ready");
  }
};

PhStepSequencerNode::PhStepSequencerNode()
    : PhRhythmNode("Step Sequencer", "1/16", {0.0f}),
      _impl(std::make_unique<Impl>(this)) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addEventOutput("notes");
  addOutput("step", "number");
  _impl->read();
}

PhStepSequencerNode::~PhStepSequencerNode() = default;

const std::string &PhStepSequencerNode::steps() const { return _impl->text; }

void PhStepSequencerNode::setSteps(const std::string &steps) {
  if (_impl->text == steps)
    return;
  _impl->text = steps;
  _impl->read();
  notifyPropertyChanged("steps");
}

int PhStepSequencerNode::step() const { return _impl->shown->load(); }

PhDiagnostic PhStepSequencerNode::status() const { return _impl->status.get(); }

void PhStepSequencerNode::process() {
  findOutput("step")->setValue(static_cast<double>(step()));
}

std::unique_ptr<PhAudioProcessor>
PhStepSequencerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<StepProcessor>(_impl->steps, _impl->shown);
}

uint64_t PhStepSequencerNode::processorSignature() const {
  return std::hash<std::string>{}(_impl->heard);
}

PhEuclideanRhythmNode::PhEuclideanRhythmNode()
    : PhRhythmNode("Euclidean Rhythm", "1/16",
                   {16.0f, 5.0f, 0.0f, 60.0f, 0.8f, 1.0f}) {
  addEventOutput("notes");
}

std::unique_ptr<PhAudioProcessor>
PhEuclideanRhythmNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<EuclideanProcessor>();
}

PhArpeggiatorNode::PhArpeggiatorNode()
    : PhRhythmNode("Arpeggiator", "1/16", {0.0f, 1.0f}) {
  addEventInput("notes");
  addEventOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhArpeggiatorNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ArpeggioProcessor>();
}

PH_REGISTRATION {
  PhEnum<PhArpeggioOrder>("ArpeggioOrder")
      .module("Graph")
      .value("Up", PhArpeggioOrder::Up)
      .value("Down", PhArpeggioOrder::Down)
      .value("UpDown", PhArpeggioOrder::UpDown)
      .value("AsPlayed", PhArpeggioOrder::AsPlayed)
      .value("Random", PhArpeggioOrder::Random)
      .value("Chord", PhArpeggioOrder::Chord);

  PhType<PhMetronomeNode>("MetronomeNode")
      .module("Graph")
      .constructor<>()
      .base<PhRhythmNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A note every step of the music, and another on the first of "
                "a bar.")
      .property("note", &PhMetronomeNode::note, &PhMetronomeNode::setNote)
      .meta(PhMeta::Description, "The note of a step; 60 is middle C.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("barNote", &PhMetronomeNode::barNote,
                &PhMetronomeNode::setBarNote)
      .meta(PhMeta::Description, "The note a bar begins with.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("velocity", &PhMetronomeNode::velocity,
                &PhMetronomeNode::setVelocity)
      .meta(PhMeta::Description, "How hard those between the bars are played.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhStepSequencerNode>("StepSequencerNode")
      .module("Graph")
      .constructor<>()
      .base<PhRhythmNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays a written pattern over and over, a step at a time.")
      .property("steps", &PhStepSequencerNode::steps,
                &PhStepSequencerNode::setSteps)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One word a step: C4 or 60 is a note, C4+E4 a chord, . a rest, "
            "and _ lets the last go on. C4:0.5 says how hard, C4?0.3 how "
            "likely. A | between them means nothing.")
      .property("transpose", &PhStepSequencerNode::transpose,
                &PhStepSequencerNode::setTranspose)
      .meta(PhMeta::Description, "Semitones up, or down.")
      .meta(PhMeta::Min, -127)
      .meta(PhMeta::Max, 127)
      .readOnlyProperty("status", &PhStepSequencerNode::status)
      .meta(PhMeta::Description, "Whether the pattern can be read.");

  PhType<PhEuclideanRhythmNode>("EuclideanRhythmNode")
      .module("Graph")
      .constructor<>()
      .base<PhRhythmNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "So many hits, spread as evenly over so many steps as they "
                "go: 3 in 8, 5 in 16.")
      .property("steps", &PhEuclideanRhythmNode::steps,
                &PhEuclideanRhythmNode::setSteps)
      .meta(PhMeta::Description, "How many steps there are until it repeats.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .property("hits", &PhEuclideanRhythmNode::hits,
                &PhEuclideanRhythmNode::setHits)
      .meta(PhMeta::Description, "On how many of them a note is played.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 64)
      .property("rotation", &PhEuclideanRhythmNode::rotation,
                &PhEuclideanRhythmNode::setRotation)
      .meta(PhMeta::Description, "How many steps later it begins.")
      .meta(PhMeta::Min, -64)
      .meta(PhMeta::Max, 64)
      .property("note", &PhEuclideanRhythmNode::note,
                &PhEuclideanRhythmNode::setNote)
      .meta(PhMeta::Description, "The note that is played; 60 is middle C.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("velocity", &PhEuclideanRhythmNode::velocity,
                &PhEuclideanRhythmNode::setVelocity)
      .meta(PhMeta::Description, "How hard.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("chance", &PhEuclideanRhythmNode::chance,
                &PhEuclideanRhythmNode::setChance)
      .meta(PhMeta::Description, "How likely each hit is.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhArpeggiatorNode>("ArpeggiatorNode")
      .module("Graph")
      .constructor<>()
      .base<PhRhythmNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "The notes that are held, one after the other in time.")
      .property("order", &PhArpeggiatorNode::order,
                &PhArpeggiatorNode::setOrder)
      .meta(PhMeta::Description, "Which comes after which.")
      .property("octaves", &PhArpeggiatorNode::octaves,
                &PhArpeggiatorNode::setOctaves)
      .meta(PhMeta::Description, "Over how many octaves they go on.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 8);
}

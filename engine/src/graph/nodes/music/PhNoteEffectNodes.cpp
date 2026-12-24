#include "graph/nodes/music/PhNoteEffectNodes.hpp"

#include "audio/PhMusicalText.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioNotes.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>

namespace {

double quartersOf(const PhAudioProcessBlock &block, int sampleRate) {
  PhMusicalLength length;
  length.amount = phParameter(block, 0);
  length.unit = static_cast<PhMusicalLength::Unit>(
      static_cast<int>(phParameter(block, 1)));
  return std::max(1e-3, length.quarters(block.transport, sampleRate));
}

class QuantizeProcessor : public PhAudioProcessor {
private:
  // A note that waits, or is on: its end is as late as its beginning was.
  struct Late {
    uint32_t note = 0;
    int64_t by = 0;
  };
  std::array<Late, 128> _late;
  size_t _count = 0;
  PhAudioEventQueue _waiting;
  int _sampleRate = 48000;
  uint32_t _jumps = 0;
  bool _running = false;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<QuantizeProcessor *>(&previous))
      *this = *from;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const PhAudioTransport &now = block.transport;
    if (_running && (!now.playing || now.jumps != _jumps)) {
      // The line they wait for will not come.
      _waiting.end(0, *out);
      _count = 0;
    }
    _running = now.playing;
    _jumps = now.jumps;

    const double step = quartersOf(block, _sampleRate);
    const double tolerance = phParameter(block, 2);
    for (const PhAudioEvent &event : block.eventsIn()) {
      int64_t by = 0;
      if (event.type == PhAudioEventType::Silence) {
        _waiting.end(event.offset, *out);
        _count = 0;
      } else if (event.type == PhAudioEventType::NoteOn && now.playing) {
        const double place = (now.quarter + event.offset * now.perFrame) / step;
        const double past = place - std::floor(place);
        if (past > tolerance && past < 1.0 - 1e-6)
          by = std::llround((1.0 - past) * step / now.perFrame);
        if (by > 0 && _count < _late.size())
          _late[_count++] = {event.note, by};
        else
          by = 0;
      } else if (event.type == PhAudioEventType::NoteOff) {
        const auto end = _late.begin() + static_cast<std::ptrdiff_t>(_count);
        const auto at = std::find_if(_late.begin(), end, [&](const Late &l) {
          return l.note == event.note;
        });
        if (at != end) {
          by = at->by;
          *at = _late[--_count];
        }
      }
      if (by == 0 || !_waiting.add(event, now.frame + event.offset + by))
        out->add(event);
    }
    _waiting.run(now.frame, block.frames, *out);
  }
};

class LengthProcessor : public PhAudioProcessor {
private:
  PhAudioEventQueue _ends;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<LengthProcessor *>(&previous))
      _ends = from->_ends;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const PhAudioTransport &now = block.transport;
    const double quarters = quartersOf(block, _sampleRate);
    const auto length = static_cast<int64_t>(std::max(
        1.0, now.perFrame > 0.0 ? std::round(quarters / now.perFrame) : 1.0));
    for (const PhAudioEvent &event : block.eventsIn()) {
      if (event.type == PhAudioEventType::NoteOff)
        continue;
      if (event.type == PhAudioEventType::Silence)
        _ends.end(event.offset, *out);
      out->add(event);
      if (event.type != PhAudioEventType::NoteOn)
        continue;
      PhAudioEvent end = event;
      end.type = PhAudioEventType::NoteOff;
      end.value = 0.0f;
      if (!_ends.add(end, now.frame + event.offset + length)) {
        end.offset = block.frames - 1;
        out->add(end);
      }
    }
    _ends.run(now.frame, block.frames, *out);
  }
};

// The nearest key of the scale, the lower of two as near.
int onScale(int number, uint16_t scale, int root) {
  for (int off = 0; off < 12; ++off)
    for (const int at : {number - off, number + off})
      if (scale & (1u << (((at - root) % 12 + 12) % 12)))
        return at;
  return number;
}

class TransposeProcessor : public PhAudioProcessor {
private:
  // What each note that is on was made, for its end to be the same though the
  // settings have moved.
  struct On {
    uint32_t note = 0;
    int number = 0;
  };
  std::array<On, 128> _on;
  size_t _count = 0;

public:
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<TransposeProcessor *>(&previous))
      *this = *from;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const auto semitones = static_cast<int>(phParameter(block, 0));
    const uint16_t scale = phMusicalScaleKeys(
        static_cast<PhMusicalScale>(static_cast<int>(phParameter(block, 1))));
    const auto root = static_cast<int>(phParameter(block, 2));
    const auto made = [&](int number) {
      return onScale(number + semitones, scale, root);
    };
    for (PhAudioEvent event : block.eventsIn()) {
      const auto end = _on.begin() + static_cast<std::ptrdiff_t>(_count);
      const auto at = std::find_if(_on.begin(), end, [&](const On &on) {
        return on.note == event.note;
      });
      switch (event.type) {
      case PhAudioEventType::NoteOn: {
        const int number = made(event.number);
        if (number < 0 || number > 127 || _count == _on.size())
          continue;
        _on[_count++] = {event.note, number};
        event.number = static_cast<int16_t>(number);
        event.value =
            std::clamp(event.value * phParameter(block, 3), 0.0f, 1.0f);
        break;
      }
      case PhAudioEventType::NoteOff:
        if (at == end)
          continue; // it was never on
        event.number = static_cast<int16_t>(at->number);
        *at = _on[--_count];
        break;
      case PhAudioEventType::Silence:
        _count = 0;
        break;
      default:
        break;
      }
      out->add(event);
    }
  }
};

} // namespace

uint16_t phMusicalScaleKeys(PhMusicalScale scale) {
  const auto maskOf = [](std::initializer_list<int> keys) {
    uint16_t mask = 0;
    for (const int key : keys)
      mask = static_cast<uint16_t>(mask | (1u << key));
    return mask;
  };
  switch (scale) {
  case PhMusicalScale::Major:
    return maskOf({0, 2, 4, 5, 7, 9, 11});
  case PhMusicalScale::Minor:
    return maskOf({0, 2, 3, 5, 7, 8, 10});
  case PhMusicalScale::HarmonicMinor:
    return maskOf({0, 2, 3, 5, 7, 8, 11});
  case PhMusicalScale::Dorian:
    return maskOf({0, 2, 3, 5, 7, 9, 10});
  case PhMusicalScale::Mixolydian:
    return maskOf({0, 2, 4, 5, 7, 9, 10});
  case PhMusicalScale::MajorPentatonic:
    return maskOf({0, 2, 4, 7, 9});
  case PhMusicalScale::MinorPentatonic:
    return maskOf({0, 3, 5, 7, 10});
  case PhMusicalScale::Blues:
    return maskOf({0, 3, 5, 6, 7, 10});
  case PhMusicalScale::WholeTone:
    return maskOf({0, 2, 4, 6, 8, 10});
  case PhMusicalScale::Chromatic:
    break;
  }
  return 0xfff;
}

PhQuantizeNode::PhQuantizeNode()
    : PhSignalSettingsNode("Quantize", {0.25f, 0.0f, 0.2f}) {
  addEventInput("notes");
  addEventOutput("out");
}

void PhQuantizeNode::setEvery(const std::string &every) {
  if (_every == every)
    return;
  _every = every;
  if (const auto length = PhMusicalLength::parse(every)) {
    setSetting(0, static_cast<float>(length->amount), 1e-3f, 1e4f, "every");
    setSetting(1, static_cast<float>(length->unit), 0.0f, 2.0f, "every");
  }
  notifyPropertyChanged("every");
}

std::string PhQuantizeNode::everyOptions() const {
  return PhMusicalLength::options();
}

std::unique_ptr<PhAudioProcessor>
PhQuantizeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<QuantizeProcessor>();
}

PhNoteLengthNode::PhNoteLengthNode()
    : PhSignalSettingsNode("Note Length", {0.25f, 0.0f}) {
  addEventInput("notes");
  addEventOutput("out");
}

void PhNoteLengthNode::setLength(const std::string &length) {
  if (_length == length)
    return;
  _length = length;
  if (const auto read = PhMusicalLength::parse(length)) {
    setSetting(0, static_cast<float>(read->amount), 1e-3f, 1e4f, "length");
    setSetting(1, static_cast<float>(read->unit), 0.0f, 2.0f, "length");
  }
  notifyPropertyChanged("length");
}

std::string PhNoteLengthNode::lengthOptions() const {
  return PhMusicalLength::options();
}

std::unique_ptr<PhAudioProcessor>
PhNoteLengthNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<LengthProcessor>();
}

PhTransposeNode::PhTransposeNode()
    : PhSignalSettingsNode("Transpose", {0.0f, 0.0f, 0.0f, 1.0f}) {
  addEventInput("notes");
  addEventOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhTransposeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<TransposeProcessor>();
}

PH_REGISTRATION {
  PhType<PhQuantizeNode>("QuantizeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes put in time: each waits for the next step of the music.")
      .method("everyOptions", &PhQuantizeNode::everyOptions)
      .property("every", &PhQuantizeNode::every, &PhQuantizeNode::setEvery)
      .meta(PhMeta::OptionsMethod, "everyOptions")
      .meta(PhMeta::Description, "How long a step is: 1/16, 1/8t, 1 bar.")
      .property("tolerance", &PhQuantizeNode::tolerance,
                &PhQuantizeNode::setTolerance)
      .meta(PhMeta::Description,
            "How late a note may be, of a step, and still be played at once.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhNoteLengthNode>("NoteLengthNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes that are all as long, however long they were held.")
      .method("lengthOptions", &PhNoteLengthNode::lengthOptions)
      .property("length", &PhNoteLengthNode::length,
                &PhNoteLengthNode::setLength)
      .meta(PhMeta::OptionsMethod, "lengthOptions")
      .meta(PhMeta::Description, "How long: 1/16, 1 bar, 100 ms.");

  PhEnum<PhMusicalScale>("MusicalScale")
      .module("Graph")
      .value("Chromatic", PhMusicalScale::Chromatic)
      .value("Major", PhMusicalScale::Major)
      .value("Minor", PhMusicalScale::Minor)
      .value("HarmonicMinor", PhMusicalScale::HarmonicMinor)
      .value("Dorian", PhMusicalScale::Dorian)
      .value("Mixolydian", PhMusicalScale::Mixolydian)
      .value("MajorPentatonic", PhMusicalScale::MajorPentatonic)
      .value("MinorPentatonic", PhMusicalScale::MinorPentatonic)
      .value("Blues", PhMusicalScale::Blues)
      .value("WholeTone", PhMusicalScale::WholeTone);

  PhType<PhTransposeNode>("TransposeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes higher or lower, and onto the notes of a scale.")
      .property("semitones", &PhTransposeNode::semitones,
                &PhTransposeNode::setSemitones)
      .meta(PhMeta::Description, "How much higher, or lower.")
      .meta(PhMeta::Min, -127)
      .meta(PhMeta::Max, 127)
      .property("scale", &PhTransposeNode::scale, &PhTransposeNode::setScale)
      .meta(PhMeta::Description,
            "A note that is not in it is played as the nearest that is.")
      .property("root", &PhTransposeNode::root, &PhTransposeNode::setRoot)
      .meta(PhMeta::Description, "What the scale begins on: 0 is C, 11 is B.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 11)
      .property("velocity", &PhTransposeNode::velocity,
                &PhTransposeNode::setVelocity)
      .meta(PhMeta::Description, "How hard they are played, times this.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.01);
}

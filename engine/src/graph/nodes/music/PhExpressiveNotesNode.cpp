#include "graph/nodes/music/PhExpressiveNotesNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace {

constexpr float kUntold = std::numeric_limits<float>::quiet_NaN();
// What the wheel of one note of an expressive instrument is, in semitones.
constexpr float kNoteRange = 48.0f;
constexpr int16_t kWhole = 1;   // the channel of what is of every note
constexpr int16_t kTimbre = 74; // the controller that is of one note
// After a rest as long the instrument is told again how the channels are used:
// it may have been plugged in since.
constexpr int kRest = 10; // seconds

class ExpressiveProcessor : public PhAudioProcessor {
private:
  // How a channel that comes in stands.
  struct Source {
    float bend = 0.0f;
    float pressure = 0.0f;
    float timbre = kUntold;
  };
  // And one that goes out: whose notes it has, and what it was told.
  struct Member {
    size_t source = 0;
    int on = 0;
    uint64_t since = 0; // the last note began or ended, in their order
    // The pressure on its key alone, which counts before that of the source.
    float pressed = kUntold;
    float bend = kUntold;
    float pressure = kUntold;
    float timbre = kUntold;
  };
  struct On {
    uint32_t note = 0;
    size_t member = 0;
  };
  std::array<Source, 17> _sources;
  std::array<Member, PhExpressiveNotesNode::kMostVoices> _members;
  std::array<On, 128> _on;
  size_t _count = 0;
  uint64_t _order = 0;
  int _told = 0; // how many channels for notes the instrument knows of
  int64_t _ended = 0;
  int _sampleRate = 48000;

  static int16_t channelOf(size_t member) {
    return static_cast<int16_t>(member + 2);
  }

  static void say(PhAudioEventType type, int16_t channel, int16_t number,
                  float value, int offset, PhAudioEventList &out) {
    PhAudioEvent event;
    event.type = type;
    event.channel = channel;
    event.number = number;
    event.value = value;
    event.offset = offset;
    out.append(event);
  }

  // How many channels are for notes: the registered parameter 6, on the first.
  // Whoever is told that starts from the beginning.
  void configure(int voices, int offset, PhAudioEventList &out) {
    const auto control = [&](int16_t number, int value) {
      say(PhAudioEventType::Control, kWhole, number,
          static_cast<float>(value) / 127.0f, offset, out);
    };
    control(101, 0);
    control(100, 6);
    control(6, voices);
    control(101, 127);
    control(100, 127);
    _told = voices;
    for (Member &member : _members)
      member.bend = member.pressure = member.timbre = kUntold;
  }

  // A member as its source stands, of which it is told what is new to it.
  void tell(size_t index, float range, int offset, PhAudioEventList &out) {
    Member &member = _members[index];
    const Source &source = _sources[member.source];
    const auto set = [&](float &told, float value, PhAudioEventType type,
                         int16_t number) {
      if (told == value)
        return;
      told = value;
      say(type, channelOf(index), number, value, offset, out);
    };
    set(member.bend, std::clamp(source.bend * range / kNoteRange, -1.0f, 1.0f),
        PhAudioEventType::PitchBend, 0);
    set(member.pressure,
        std::isnan(member.pressed) ? source.pressure : member.pressed,
        PhAudioEventType::Pressure, 0);
    // Half is where it rests; an instrument nobody turns it of is not told.
    if (!std::isnan(source.timbre) || !std::isnan(member.timbre))
      set(member.timbre, std::isnan(source.timbre) ? 0.5f : source.timbre,
          PhAudioEventType::Control, kTimbre);
  }

  // The one with the fewest notes, and of those the one that rests longest: a
  // note that fades is not bent with another.
  size_t choose(int voices) const {
    size_t best = 0;
    for (size_t i = 1; i < static_cast<size_t>(voices); ++i)
      if (_members[i].on != _members[best].on
              ? _members[i].on < _members[best].on
              : _members[i].since < _members[best].since)
        best = i;
    return best;
  }

  On *find(uint32_t note) {
    const auto end = _on.begin() + static_cast<std::ptrdiff_t>(_count);
    const auto found = std::find_if(
        _on.begin(), end, [&](const On &on) { return on.note == note; });
    return found == end ? nullptr : &*found;
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<ExpressiveProcessor *>(&previous))
      *this = *from;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const int voices = std::clamp(static_cast<int>(phParameter(block, 0)), 1,
                                  PhExpressiveNotesNode::kMostVoices);
    const float range = phParameter(block, 1);
    // An instrument that is told lets go of what it plays.
    if (_told != voices && _count == 0)
      configure(voices, 0, *out);
    const PhAudioEvent *whole = nullptr; // the last that went to the first
    for (const PhAudioEvent &event : block.eventsIn()) {
      const auto from =
          static_cast<size_t>(std::clamp<int>(event.channel, 0, 16));
      const int64_t now = block.transport.frame + event.offset;
      const auto turn = [&](float &knob) {
        knob = event.value;
        for (size_t i = 0; i < _members.size(); ++i)
          if (_members[i].source == from)
            tell(i, range, event.offset, *out);
      };
      PhAudioEvent made = event;
      switch (event.type) {
      case PhAudioEventType::NoteOn: {
        if (_count == _on.size())
          break;
        if (_count == 0 &&
            now - _ended > static_cast<int64_t>(kRest) * _sampleRate)
          configure(voices, event.offset, *out);
        const size_t index = choose(voices);
        Member &member = _members[index];
        member.source = from;
        member.pressed = kUntold;
        ++member.on;
        member.since = ++_order;
        tell(index, range, event.offset, *out);
        _on[_count++] = {event.note, index};
        made.channel = channelOf(index);
        out->append(made);
        break;
      }
      case PhAudioEventType::NoteOff:
        if (On *on = find(event.note)) {
          made.channel = channelOf(on->member);
          --_members[on->member].on;
          _members[on->member].since = ++_order;
          *on = _on[--_count];
          _ended = now;
          out->append(made);
        }
        break;
      case PhAudioEventType::Pressure:
        if (event.note == 0) {
          for (Member &member : _members)
            if (member.source == from)
              member.pressed = kUntold;
          turn(_sources[from].pressure);
        } else if (const On *on = find(event.note)) {
          _members[on->member].pressed = event.value;
          tell(on->member, range, event.offset, *out);
        }
        break;
      case PhAudioEventType::PitchBend:
        turn(_sources[from].bend);
        break;
      case PhAudioEventType::Silence:
        _count = 0;
        for (Member &member : _members)
          member.on = 0;
        _ended = now;
        out->append(event);
        break;
      case PhAudioEventType::Control:
        if (event.number == kTimbre) {
          turn(_sources[from].timbre);
          break;
        }
        [[fallthrough]];
      case PhAudioEventType::Program:
        // One knob that came on every channel at once is one knob.
        if (whole && whole->type == event.type &&
            whole->number == event.number && whole->value == event.value &&
            whole->offset == event.offset && whole->channel != event.channel)
          break;
        whole = &event;
        made.channel = kWhole;
        out->append(made);
        break;
      }
    }
  }
};

} // namespace

PhExpressiveNotesNode::PhExpressiveNotesNode()
    : PhSignalSettingsNode("Expressive Notes", {15.0f, 2.0f}) {
  addEventInput("notes");
  addEventOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhExpressiveNotesNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ExpressiveProcessor>();
}

PH_REGISTRATION {
  PhType<PhExpressiveNotesNode>("ExpressiveNotesNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes for an MPE instrument, a plugin or one on MIDI: each on "
                "a channel of its own, so that it is bent and pressed by "
                "itself. Notes that are to be bent apart come on channels of "
                "their own.")
      .property("voices", &PhExpressiveNotesNode::voices,
                &PhExpressiveNotesNode::setVoices)
      .meta(PhMeta::Description,
            "How many channels there are for notes, from the second on.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhExpressiveNotesNode::kMostVoices)
      .property("bendRange", &PhExpressiveNotesNode::bendRange,
                &PhExpressiveNotesNode::setBendRange)
      .meta(PhMeta::Description,
            "How many semitones the wheel that comes in is, each way: 48 of an "
            "expressive instrument. The one that goes out is 48.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 96.0);
}

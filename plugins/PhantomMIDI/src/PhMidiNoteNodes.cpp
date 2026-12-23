#include "PhMidiNoteNodes.hpp"

#include <audio/dsp/PhAudioMath.hpp>
#include <audio/dsp/PhAudioNotes.hpp>
#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMidiDeviceResource.hpp"

#include <algorithm>
#include <array>
#include <bit>

namespace {

// How far the wheel of a whole expressive instrument bends, and that of one of
// its notes, in semitones: what they are unless they are told otherwise.
constexpr float kWholeRange = 2.0f;
constexpr float kNoteRange = 48.0f;

class PlayedProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhAudioEventLog> _log;
  uint64_t _place;
  PhAudioEventQueue _waiting;
  bool _silences = false;
  std::array<float, 17> _bends{};

  void take(PhAudioEvent event, int64_t frame, int channel, bool expressive,
            const PhAudioProcessBlock &block, PhAudioEventList &out) {
    // An end goes through whatever is chosen by now: it ends nothing that did
    // not begin here.
    if (!expressive && channel > 0 && event.channel != channel &&
        event.type != PhAudioEventType::NoteOff)
      return;
    const int64_t begin = block.transport.frame;
    const auto add = [&](const PhAudioEvent &one) {
      if (_waiting.add(one, frame))
        return;
      PhAudioEvent now = one;
      now.offset = static_cast<int>(
          std::clamp<int64_t>(frame - begin, 0, block.frames - 1));
      out.add(now);
    };
    // A pedal or a knob on the first channel is that of the whole instrument,
    // so of each of its notes; as is the pressure there.
    const bool isWhole =
        expressive && event.channel == 1 &&
        (event.type == PhAudioEventType::Control ||
         (event.type == PhAudioEventType::Pressure && event.note == 0));
    if (isWhole)
      for (int16_t of = 2; of < static_cast<int16_t>(_bends.size()); ++of) {
        PhAudioEvent one = event;
        one.channel = of;
        add(one);
      }
    if (!expressive || event.type != PhAudioEventType::PitchBend) {
      add(event);
      return;
    }
    const auto from =
        static_cast<size_t>(std::clamp<int>(event.channel, 1, 16));
    _bends[from] = event.value;
    const auto bend = [&](size_t of) {
      event.channel = static_cast<int16_t>(of);
      event.value = std::clamp(
          _bends[of] + _bends[1] * kWholeRange / kNoteRange, -1.0f, 1.0f);
      add(event);
    };
    if (from != 1) {
      bend(from);
      return;
    }
    for (size_t of = 2; of < _bends.size(); ++of)
      bend(of);
  }

public:
  explicit PlayedProcessor(std::shared_ptr<const PhAudioEventLog> log)
      : _log(std::move(log)), _place(_log ? _log->end() : 0) {}

  void takeOver(PhAudioProcessor &previous) override {
    const auto *from = dynamic_cast<PlayedProcessor *>(&previous);
    if (!from)
      return;
    if (from->_log != _log) {
      _silences = true; // what the other instrument held
      return;
    }
    _place = from->_place;
    _waiting = from->_waiting;
    _silences = from->_silences;
    _bends = from->_bends;
  }

  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    if (_silences) {
      PhAudioEvent silence;
      silence.type = PhAudioEventType::Silence;
      out->add(silence);
      _silences = false;
    }
    if (!_log)
      return;
    const auto channel = static_cast<int>(phParameter(block, 0));
    const bool expressive = phParameter(block, 1) != 0.0f;
    PhAudioEvent event;
    int64_t frame = 0;
    while (_log->read(_place, event, frame))
      take(event, frame, channel, expressive, block, *out);
    _waiting.run(block.transport.frame, block.frames, *out);
  }
};

class SentProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<PhAudioEventLog> _log;

public:
  explicit SentProcessor(std::shared_ptr<PhAudioEventLog> log)
      : _log(std::move(log)) {}

  void process(const PhAudioProcessBlock &block) override {
    for (const PhAudioEvent &event : block.eventsIn())
      _log->add(event, block.transport.frame + event.offset);
  }
};

} // namespace

// ── From a device ──────────────────────────────────────────────────────────

PhMidiToNotesNode::PhMidiToNotesNode()
    : PhSignalSettingsNode("MIDI to Notes", {0.0f, 0.0f}) {
  addEventOutput("notes");
}

PhMidiToNotesNode::~PhMidiToNotesNode() = default;

PhRef<PhMidiDeviceResource> PhMidiToNotesNode::device() const {
  return _device;
}

void PhMidiToNotesNode::setDevice(PhRef<PhMidiDeviceResource> device) {
  if (_device.shared() == device.shared())
    return;
  _device = device.shared();
  notifyPropertyChanged("device");
}

std::unique_ptr<PhAudioProcessor>
PhMidiToNotesNode::createProcessor(const PhAudioProcessSetup &) const {
  const auto *device = _device.get();
  return std::make_unique<PlayedProcessor>(device ? device->played() : nullptr);
}

uint64_t PhMidiToNotesNode::processorSignature() const {
  const auto *device = _device.get();
  return device ? std::bit_cast<uintptr_t>(device->played().get()) : 0;
}

// ── To a device ────────────────────────────────────────────────────────────

struct PhNotesToMidiNode::Impl {
  std::shared_ptr<PhAudioEventLog> log = std::make_shared<PhAudioEventLog>();
  PhRef<PhMidiDeviceResource> device;
  int channel = 0;
  bool started = false;

  void connect() {
    if (auto *to = device.get(); to && started)
      to->addScore(log, channel);
  }
  void disconnect() {
    if (auto *to = device.get())
      to->removeScore(log);
  }
};

PhNotesToMidiNode::PhNotesToMidiNode()
    : PhSignalSettingsNode("Notes to MIDI", {}),
      _impl(std::make_unique<Impl>()) {
  addEventInput("notes");
}

PhNotesToMidiNode::~PhNotesToMidiNode() { _impl->disconnect(); }

PhRef<PhMidiDeviceResource> PhNotesToMidiNode::device() const {
  return _impl->device;
}

void PhNotesToMidiNode::setDevice(PhRef<PhMidiDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->disconnect();
  _impl->device = device.shared();
  _impl->connect();
  notifyPropertyChanged("device");
}

int PhNotesToMidiNode::channel() const { return _impl->channel; }
void PhNotesToMidiNode::setChannel(int channel) {
  channel = std::clamp(channel, 0, 16);
  if (_impl->channel == channel)
    return;
  _impl->disconnect(); // the notes that are on end where they began
  _impl->channel = channel;
  _impl->connect();
  notifyPropertyChanged("channel");
}

void PhNotesToMidiNode::onStart() {
  _impl->started = true;
  _impl->connect();
}

void PhNotesToMidiNode::onStop() {
  _impl->started = false;
  _impl->disconnect();
}

std::unique_ptr<PhAudioProcessor>
PhNotesToMidiNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<SentProcessor>(_impl->log);
}

PH_REGISTRATION {
  PhType<PhMidiToNotesNode>("MidiToNotesNode")
      .module("MIDI")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::Label, "MIDI to Notes")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "What is played on a MIDI device, as notes for the Music "
                "nodes, on the sample it is played at.")
      .property("device", &PhMidiToNotesNode::device,
                &PhMidiToNotesNode::setDevice)
      .meta(PhMeta::Description, "The MIDI Device asset to listen to.")
      .property("channel", &PhMidiToNotesNode::channel,
                &PhMidiToNotesNode::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "The MIDI channel, 1 to 16. 0 is any.")
      .property("expressive", &PhMidiToNotesNode::expressive,
                &PhMidiToNotesNode::setExpressive)
      .meta(PhMeta::Description,
            "For an MPE instrument, which has a channel for each note so that "
            "each is bent by itself. Takes every channel; set the bend range "
            "of what plays the notes to 48.");

  PhType<PhNotesToMidiNode>("NotesToMidiNode")
      .module("MIDI")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::Label, "Notes to MIDI")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays the notes on a MIDI device, as they would be heard "
                "from the speakers.")
      .property("device", &PhNotesToMidiNode::device,
                &PhNotesToMidiNode::setDevice)
      .meta(PhMeta::Description, "The MIDI Device asset to play.")
      .property("channel", &PhNotesToMidiNode::channel,
                &PhNotesToMidiNode::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description,
            "The MIDI channel, 1 to 16. 0 is the one each note has.");
}

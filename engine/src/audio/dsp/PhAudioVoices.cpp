#include "audio/dsp/PhAudioVoices.hpp"

#include "audio/dsp/PhAudioMath.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace {

// Below this a sound is over: a hundred decibels down.
constexpr float kSilence = 1e-5f;
constexpr size_t kChannels = 17; // counted from 1

// The three pedals of a piano, of the controllers.
constexpr int kSustain = 64;
constexpr int kSostenuto = 66; // holds the notes that are on as it goes down
constexpr int kSoft = 67;      // makes those that begin while it is down softer
constexpr float kSoftly = 2.0f / 3.0f;

size_t channelOf(const PhAudioEvent &event) {
  return static_cast<size_t>(std::clamp<int>(event.channel, 0, 16));
}

struct Voice {
  // Its last note, on or not.
  uint32_t note = 0;
  int16_t number = 0;
  size_t channel = 0;
  size_t pin = 0;
  bool held = false;
  bool pedalled = false; // let go of, and held by a pedal
  bool caught = false;   // on as the sostenuto pedal went down, which holds it
  bool awake = false;
  bool pressed = false; // told of a pressure that is only its note's
  uint64_t began = 0;   // in the order the notes came
  float level = 0.0f;   // falls slowly, so that a wave's rest is not silence
  int64_t silent = 0;   // frames
  uint32_t wakes = 0;

  bool isOn() const { return held || pedalled; }
};

// How the knobs of each channel stand. One nobody has moved is not told of.
struct Knobs {
  static constexpr float kUntouched = -2.0f;
  std::array<std::array<float, 128>, kChannels> controls;
  std::array<float, kChannels> bends;
  std::array<float, kChannels> pressures;

  Knobs() {
    for (auto &channel : controls)
      channel.fill(kUntouched);
    bends.fill(kUntouched);
    pressures.fill(kUntouched);
  }

  void take(const PhAudioEvent &event) {
    const size_t channel = channelOf(event);
    if (event.type == PhAudioEventType::PitchBend)
      bends[channel] = event.value;
    else if (event.type == PhAudioEventType::Pressure)
      pressures[channel] = event.value;
    else if (event.type == PhAudioEventType::Control && event.number >= 0 &&
             event.number < 128)
      controls[channel][static_cast<size_t>(event.number)] = event.value;
  }

  void tell(size_t channel, int offset, PhAudioEventList &out) const {
    PhAudioEvent event;
    event.offset = offset;
    event.channel = static_cast<int16_t>(channel);
    const auto say = [&](PhAudioEventType type, size_t number, float value) {
      // The note itself matters more than a hundred knobs.
      if (value == kUntouched || out.size() >= PhAudioEventList::kRoom / 2)
        return;
      event.type = type;
      event.number = static_cast<int16_t>(number);
      event.value = value;
      out.append(event);
    };
    say(PhAudioEventType::PitchBend, 0, bends[channel]);
    say(PhAudioEventType::Pressure, 0, pressures[channel]);
    for (size_t i = 0; i < 128; ++i)
      say(PhAudioEventType::Control, i, controls[channel][i]);
  }
};

} // namespace

struct PhAudioVoicesProcessor::Impl {
  std::vector<std::unique_ptr<PhAudioChain>> chains;
  std::vector<Voice> voices;
  bool apart = false;
  std::shared_ptr<std::atomic<int>> playing;

  std::unique_ptr<Knobs> knobs = std::make_unique<Knobs>();
  std::array<bool, kChannels> sustain{};
  std::array<bool, kChannels> sostenuto{};
  std::array<float, kChannels> soft{};
  uint64_t notes = 0;
  int sampleRate = 48000;
  int latency = 0;

  // What each voice is played: by voice, then by pin.
  size_t pins = 0;
  std::vector<std::unique_ptr<PhAudioEventList>> played;
  std::vector<const PhAudioEventList *> playedTo;
  // The outputs as a voice sees them.
  std::vector<PhAudioPort> ports;

  PhAudioEventList &listOf(size_t voice, size_t pin) {
    return *played[voice * pins + pin];
  }

  void end(size_t index, int offset) {
    Voice &voice = voices[index];
    if (!voice.isOn())
      return;
    voice.held = voice.pedalled = voice.caught = false;
    PhAudioEvent event;
    event.type = PhAudioEventType::NoteOff;
    event.offset = offset;
    event.channel = static_cast<int16_t>(voice.channel);
    event.number = voice.number;
    event.note = voice.note;
    listOf(index, voice.pin).append(event);
  }

  // The voice a new note is to have; none past the end.
  size_t choose(PhVoiceStealing stealing) const {
    const size_t none = voices.size();
    size_t best = none;
    for (size_t i = 0; i < voices.size(); ++i)
      if (!voices[i].awake)
        return i;
    for (size_t i = 0; i < voices.size(); ++i)
      if (!voices[i].isOn() &&
          (best == none || voices[i].level < voices[best].level))
        best = i;
    if (best != none || stealing == PhVoiceStealing::None)
      return best;
    // One that only the pedal holds before one a finger does.
    const auto comesFirst = [&](const Voice &a, const Voice &b) {
      if (a.held != b.held)
        return b.held;
      return stealing == PhVoiceStealing::Quietest ? a.level < b.level
                                                   : a.began < b.began;
    };
    best = 0;
    for (size_t i = 1; i < voices.size(); ++i)
      if (comesFirst(voices[i], voices[best]))
        best = i;
    return best;
  }

  void begin(PhAudioEvent event, size_t pin, PhVoiceStealing stealing,
             bool hasPedal) {
    const size_t index = choose(stealing);
    if (index >= voices.size())
      return;
    end(index, event.offset);
    Voice &voice = voices[index];
    const size_t channel = channelOf(event);
    if (!voice.awake || voice.channel != channel)
      knobs->tell(channel, event.offset, listOf(index, pin));
    if (voice.pressed) { // by the note before
      PhAudioEvent none;
      none.type = PhAudioEventType::Pressure;
      none.offset = event.offset;
      none.channel = static_cast<int16_t>(channel);
      none.value = std::max(0.0f, knobs->pressures[channel]);
      listOf(index, pin).append(none);
      voice.pressed = false;
    }
    if (!voice.awake)
      ++voice.wakes;
    voice.awake = true;
    voice.held = true;
    voice.note = event.note;
    voice.number = event.number;
    voice.channel = channel;
    voice.pin = pin;
    voice.began = ++notes;
    // Not the quietest for having only just begun.
    voice.level = 1.0f;
    voice.silent = 0;
    if (hasPedal)
      event.value *= 1.0f - (1.0f - kSoftly) * soft[channel];
    listOf(index, pin).append(event);
  }

  void take(const PhAudioEvent &event, size_t pin, PhVoiceStealing stealing,
            bool hasPedal) {
    const size_t channel = channelOf(event);
    switch (event.type) {
    case PhAudioEventType::NoteOn:
      begin(event, pin, stealing, hasPedal);
      return;
    case PhAudioEventType::NoteOff:
      for (size_t i = 0; i < voices.size(); ++i) {
        Voice &voice = voices[i];
        if (!voice.held || voice.note != event.note)
          continue;
        if (hasPedal && (sustain[voice.channel] || voice.caught)) {
          voice.held = false;
          voice.pedalled = true;
        } else {
          end(i, event.offset);
        }
      }
      return;
    case PhAudioEventType::Silence:
      sustain.fill(false);
      sostenuto.fill(false);
      for (size_t i = 0; i < voices.size(); ++i) {
        if (voices[i].pin != pin)
          continue;
        voices[i].held = voices[i].pedalled = voices[i].caught = false;
        if (voices[i].awake)
          listOf(i, pin).append(event);
      }
      return;
    case PhAudioEventType::Control:
      if (event.number == kSustain) {
        sustain[channel] = event.value >= 0.5f;
        release(channel, event.offset);
      } else if (event.number == kSostenuto) {
        // Down again while it is down, it catches nothing more.
        const bool isDown = event.value >= 0.5f;
        if (isDown != sostenuto[channel])
          for (Voice &voice : voices)
            if (voice.channel == channel)
              voice.caught = isDown && voice.isOn();
        sostenuto[channel] = isDown;
        release(channel, event.offset);
      } else if (event.number == kSoft) {
        soft[channel] = std::clamp(event.value, 0.0f, 1.0f);
      }
      break;
    default:
      break;
    }
    // Of one note, it is only that one's.
    const bool ofOne =
        event.type == PhAudioEventType::Pressure && event.note != 0;
    if (!ofOne)
      knobs->take(event);
    for (size_t i = 0; i < voices.size(); ++i)
      if (voices[i].awake && (ofOne ? voices[i].note == event.note
                                    : voices[i].channel == channel)) {
        voices[i].pressed = voices[i].pressed || ofOne;
        listOf(i, pin).append(event);
      }
  }

  // What no pedal holds any longer ends.
  void release(size_t channel, int offset) {
    for (size_t i = 0; i < voices.size(); ++i)
      if (voices[i].pedalled && voices[i].channel == channel &&
          !sustain[channel] && !voices[i].caught)
        end(i, offset);
  }
};

PhAudioVoicesProcessor::PhAudioVoicesProcessor(
    std::vector<std::unique_ptr<PhAudioChain>> voices, bool apart,
    std::shared_ptr<std::atomic<int>> playing, int latency)
    : _impl(std::make_unique<Impl>()) {
  _impl->chains = std::move(voices);
  _impl->voices.resize(_impl->chains.size());
  _impl->apart = apart;
  _impl->playing = std::move(playing);
  _impl->latency = std::max(latency, 0);
}

PhAudioVoicesProcessor::~PhAudioVoicesProcessor() = default;

void PhAudioVoicesProcessor::prepare(const PhAudioProcessSetup &setup) {
  _impl->sampleRate = std::max(1, setup.sampleRate);
  const int count = static_cast<int>(_impl->chains.size());
  for (int i = 0; i < count; ++i) {
    PhAudioProcessSetup own = setup;
    // Of voices in voices, each is another too.
    own.voice = setup.voice * count + i;
    own.voices = setup.voices * count;
    _impl->chains[static_cast<size_t>(i)]->prepare(own);
  }
  const size_t pins = _impl->chains.empty()
                          ? 0
                          : _impl->chains.front()->edge().eventInputs.size();
  _impl->pins = pins;
  _impl->played.clear();
  _impl->playedTo.clear();
  for (size_t i = 0; i < pins * _impl->chains.size(); ++i) {
    _impl->played.push_back(std::make_unique<PhAudioEventList>());
    _impl->playedTo.push_back(_impl->played.back().get());
  }
  _impl->ports.assign(
      _impl->chains.empty() ? 0 : _impl->chains.front()->edge().outputs.size(),
      {});
}

void PhAudioVoicesProcessor::takeOver(PhAudioProcessor &previous) {
  auto *from = dynamic_cast<PhAudioVoicesProcessor *>(&previous);
  if (!from)
    return;
  const size_t shared =
      std::min(_impl->voices.size(), from->_impl->voices.size());
  for (size_t i = 0; i < shared; ++i) {
    _impl->chains[i]->takeOver(*from->_impl->chains[i]);
    _impl->voices[i] = from->_impl->voices[i];
    if (_impl->voices[i].pin >= _impl->pins)
      _impl->voices[i].held = _impl->voices[i].pedalled =
          _impl->voices[i].caught = false;
  }
  _impl->knobs.swap(from->_impl->knobs);
  _impl->sustain = from->_impl->sustain;
  _impl->sostenuto = from->_impl->sostenuto;
  _impl->soft = from->_impl->soft;
  _impl->notes = from->_impl->notes;
}

void PhAudioVoicesProcessor::process(const PhAudioProcessBlock &block) {
  Impl &impl = *_impl;
  for (int c = 0; c < block.outputChannels; ++c)
    std::fill_n(block.output[c], block.frames, 0.0f);

  for (const auto &list : impl.played)
    list->clear();
  const auto stealing = static_cast<PhVoiceStealing>(
      static_cast<int>(phParameter(block, PhVoicesParamStealing)));
  const bool hasPedal = phParameter(block, PhVoicesParamPedal) != 0.0f;
  if (!hasPedal)
    for (size_t i = 0; i < impl.voices.size(); ++i)
      if (impl.voices[i].pedalled)
        impl.end(i, 0);
  for (size_t pin = 0; pin < impl.pins; ++pin)
    for (const PhAudioEvent &event : block.eventsIn(static_cast<int>(pin)))
      impl.take(event, pin, stealing, hasPedal);

  const auto tail = static_cast<int64_t>(phParameter(block, PhVoicesParamTail) *
                                         impl.sampleRate) +
                    impl.latency;
  // Two thirds of the way down in a tenth of a second.
  const auto fall = static_cast<float>(
      1.0 - phApproach(0.1 / std::max(1, block.frames), impl.sampleRate));
  const auto count = static_cast<int>(impl.voices.size());
  int playing = 0;
  for (int i = 0; i < count; ++i) {
    Voice &voice = impl.voices[static_cast<size_t>(i)];
    if (impl.pins == 0)
      voice.awake = true;
    if (!voice.awake)
      continue;
    ++playing;

    PhAudioProcessBlock own = block;
    own.params = nullptr;
    own.paramCount = 0;
    own.eventInputs = impl.pins > 0 ? impl.playedTo.data() +
                                          static_cast<size_t>(i) * impl.pins
                                    : nullptr;
    own.eventInputCount = static_cast<int>(impl.pins);
    // The music went on while it rested: what keeps its place in it is told it
    // has jumped, or it would play all that it missed.
    own.transport.jumps += voice.wakes;
    if (impl.apart) {
      // Its own channels of every output.
      for (size_t p = 0; p < impl.ports.size(); ++p) {
        PhAudioPort port = block.outputPort(static_cast<int>(p));
        port.channels /= count;
        port.first += port.channels * i;
        impl.ports[p] = port;
      }
      own.outputPorts = impl.ports.data();
      own.outputPortCount = static_cast<int>(impl.ports.size());
    }
    const float highest =
        impl.chains[static_cast<size_t>(i)]->processBlock(own);

    voice.level = std::max(highest, voice.level * fall);
    voice.silent =
        voice.isOn() || highest > kSilence ? 0 : voice.silent + block.frames;
    if (impl.pins > 0 && voice.silent > tail)
      voice.awake = false;
  }
  if (impl.playing)
    impl.playing->store(playing, std::memory_order_relaxed);
}

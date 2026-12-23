#include "PhSoundFontPlayerNode.hpp"

#include <audio/dsp/PhAudioMath.hpp>
#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhSoundFont.hpp"
#include "PhSoundFontResource.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <format>
#include <vector>

namespace {

constexpr int kDrums = 9; // channel 10, as they are counted from 1
constexpr int kDrumBank = 128;

// The nearest there is: another bank's variation of an instrument is still that
// instrument.
int nearest(const PhSoundFont &font, int bank, int program) {
  int found = font.find(bank, program);
  if (found < 0)
    found = font.find(bank == kDrumBank ? kDrumBank : 0,
                      bank == kDrumBank ? 0 : program);
  return found;
}

class SoundFontProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhSoundFont> _font; // null: silent
  std::unique_ptr<PhSoundFontVoices> _voices;
  std::vector<float> _stereo;
  PhAudioGlide _volume;
  int _sampleRate = 0;

  // What the channels were last set to.
  int _bank = -1;
  int _program = -1;
  float _bendRange = -1.0f;
  bool _byChannel = false;

  void choose(int bank, int program, bool byChannel) {
    if (bank == _bank && program == _program && byChannel == _byChannel)
      return;
    _bank = bank;
    _program = program;
    _byChannel = byChannel;
    for (int c = 0; c < PhSoundFontVoices::kChannels; ++c)
      _voices->setPreset(c, byChannel && c == kDrums
                                ? nearest(*_font, kDrumBank, 0)
                                : nearest(*_font, bank, program));
  }

  void play(const PhAudioEvent &event) {
    const int channel =
        std::clamp(event.channel - 1, 0, PhSoundFontVoices::kChannels - 1);
    switch (event.type) {
    case PhAudioEventType::NoteOn:
      _voices->noteOn(channel, event.number, event.value);
      break;
    case PhAudioEventType::NoteOff:
      _voices->noteOff(channel, event.number);
      break;
    case PhAudioEventType::Control:
      _voices->control(channel, event.number, event.value);
      break;
    case PhAudioEventType::PitchBend:
      _voices->bend(channel, event.value);
      break;
    case PhAudioEventType::Silence:
      _voices->allOff();
      break;
    case PhAudioEventType::Program:
      if (_byChannel)
        _voices->setPreset(
            channel, nearest(*_font, channel == kDrums ? kDrumBank : _bank,
                             event.number));
      break;
    case PhAudioEventType::Pressure:
      break;
    }
  }

public:
  explicit SoundFontProcessor(std::shared_ptr<const PhSoundFont> font)
      : _font(std::move(font)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(setup.sampleRate, 1);
    _stereo.assign(static_cast<size_t>(std::max(setup.blockSize, 0)) * 2, 0.0f);
    _volume.prepare(0.01, _sampleRate);
    if (_font)
      _voices = std::make_unique<PhSoundFontVoices>(_font, _sampleRate);
  }

  void reset() override {
    if (_voices)
      _voices->allOff();
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<SoundFontProcessor *>(&previous);
    if (!from)
      return;
    _volume.takeOver(from->_volume);
    if (from->_font != _font || from->_sampleRate != _sampleRate)
      return;
    _voices.swap(from->_voices);
    _bank = from->_bank;
    _program = from->_program;
    _bendRange = from->_bendRange;
    _byChannel = from->_byChannel;
  }

  void process(const PhAudioProcessBlock &block) override {
    const int frames =
        std::min(block.frames, static_cast<int>(_stereo.size() / 2));
    if (!_voices || block.outputChannels < 2) {
      for (int c = 0; c < block.outputChannels; ++c)
        std::fill_n(block.output[c], block.frames, 0.0f);
      return;
    }
    choose(static_cast<int>(phParameter(block, 0)),
           static_cast<int>(phParameter(block, 1)),
           phParameter(block, 4) != 0.0f);
    if (const float range = phParameter(block, 3); range != _bendRange) {
      _bendRange = range;
      for (int c = 0; c < PhSoundFontVoices::kChannels; ++c)
        _voices->setBendRange(c, range);
    }

    int at = 0;
    const auto renderTo = [&](int end) {
      if (end > at)
        _voices->render(_stereo.data() + static_cast<size_t>(at) * 2, end - at);
      at = std::max(at, end);
    };
    for (const PhAudioEvent &event : block.eventsIn()) {
      renderTo(std::clamp(event.offset, 0, frames));
      play(event);
    }
    renderTo(frames);

    _volume.setTarget(phDecibelsToGain(phParameter(block, 2)));
    for (int f = 0; f < frames; ++f) {
      const auto volume = static_cast<float>(_volume.next());
      for (int c = 0; c < 2; ++c)
        block.output[c][f] = _stereo[static_cast<size_t>(f * 2 + c)] * volume;
    }
    for (int c = 2; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

} // namespace

PhSoundFontPlayerNode::PhSoundFontPlayerNode()
    : PhSignalSettingsNode("SoundFont Player", {0.0f, 0.0f, 0.0f, 2.0f, 0.0f}) {
  addEventInput("notes");
  addSignalOutput("out");
}

PhSoundFontPlayerNode::~PhSoundFontPlayerNode() = default;

PhRef<PhSoundFontResource> PhSoundFontPlayerNode::soundFont() const {
  return _soundFont.shared();
}
void PhSoundFontPlayerNode::setSoundFont(PhRef<PhSoundFontResource> soundFont) {
  if (_soundFont.shared() == soundFont.shared())
    return;
  _soundFont = soundFont.shared();
  notifyPropertyChanged("soundFont");
}

std::shared_ptr<const PhSoundFont> PhSoundFontPlayerNode::font() const {
  const auto *resource = _soundFont.get();
  return resource ? resource->font() : nullptr;
}

void PhSoundFontPlayerNode::setBank(int bank) {
  setSetting(0, static_cast<float>(bank), 0.0f, 16383.0f, "bank");
  notifyPropertyChanged("sound");
}
void PhSoundFontPlayerNode::setProgram(int program) {
  setSetting(1, static_cast<float>(program), 0.0f, 127.0f, "program");
  notifyPropertyChanged("sound");
}

std::string PhSoundFontPlayerNode::sound() const {
  return std::format("{}:{}", bank(), program());
}
void PhSoundFontPlayerNode::setSound(const std::string &sound) {
  int bank = 0;
  int program = 0;
  const char *end = sound.data() + sound.size();
  const auto first = std::from_chars(sound.data(), end, bank);
  if (first.ec != std::errc() || first.ptr == end || *first.ptr != ':' ||
      std::from_chars(first.ptr + 1, end, program).ec != std::errc())
    return;
  setBank(bank);
  setProgram(program);
}

PhDiagnostic PhSoundFontPlayerNode::status() const {
  const auto *resource = _soundFont.get();
  if (!resource)
    return PhDiagnostic::info("Choose a SoundFont to play the notes with.");
  const auto held = resource->font();
  if (!held)
    return resource->status();
  if (held->find(bank(), program()) >= 0 || byChannel())
    return PhDiagnostic::ok("");
  const int instead = nearest(*held, bank(), program());
  return PhDiagnostic::warning(
      instead >= 0
          ? std::format("The SoundFont has no sound {} in bank {}: {} is "
                        "heard instead.",
                        program(), bank(),
                        held->presets()[static_cast<size_t>(instead)].name)
          : std::format("The SoundFont has no sound {} in bank {}.", program(),
                        bank()));
}

uint64_t PhSoundFontPlayerNode::processorSignature() const {
  return std::bit_cast<uintptr_t>(font().get());
}

std::unique_ptr<PhAudioProcessor>
PhSoundFontPlayerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<SoundFontProcessor>(font());
}

std::string PhSoundFontPlayerNode::soundOptions() const {
  std::string text;
  if (const auto held = font())
    for (const PhSoundFontPreset &preset : held->presets())
      text += std::format("{}{}:{}\t{} ({}:{})", text.empty() ? "" : "\n",
                          preset.bank, preset.program, preset.name, preset.bank,
                          preset.program);
  return text;
}

PH_REGISTRATION {
  PhType<PhSoundFontPlayerNode>("SoundFontPlayerNode")
      .module("SoundFont")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::Label, "SoundFont Player")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays the notes with recorded instruments: a piano, strings, "
                "a drum kit. Goes by the sustain pedal, the pitch wheel and "
                "the volume and pan of the notes' channels.")
      .method("soundOptions", &PhSoundFontPlayerNode::soundOptions)
      .property("soundFont", &PhSoundFontPlayerNode::soundFont,
                &PhSoundFontPlayerNode::setSoundFont)
      .meta(PhMeta::Description, "The SoundFont asset (.sf2).")
      .property("sound", &PhSoundFontPlayerNode::sound,
                &PhSoundFontPlayerNode::setSound)
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "bank program")
      .meta(PhMeta::OptionsMethod, "soundOptions")
      .meta(PhMeta::Description, "Which of its sounds: sets Bank and Program.")
      .property("bank", &PhSoundFontPlayerNode::bank,
                &PhSoundFontPlayerNode::setBank)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 16383)
      .meta(PhMeta::Description,
            "0 has the instruments of General MIDI and 128 the drum kits; "
            "others have variations.")
      .property("program", &PhSoundFontPlayerNode::program,
                &PhSoundFontPlayerNode::setProgram)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description, "The sound in the bank.")
      .property("volume", &PhSoundFontPlayerNode::volume,
                &PhSoundFontPlayerNode::setVolume)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("bendRange", &PhSoundFontPlayerNode::bendRange,
                &PhSoundFontPlayerNode::setBendRange)
      .meta(PhMeta::Description,
            "How far the pitch wheel bends a note. 48 for an MPE instrument.")
      .meta(PhMeta::Unit, "st")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 96.0)
      .meta(PhMeta::Step, 1.0)
      .property("byChannel", &PhSoundFontPlayerNode::byChannel,
                &PhSoundFontPlayerNode::setByChannel)
      .meta(PhMeta::Description,
            "For a whole MIDI file: each channel has the sound it asks for, "
            "and channel 10 is drums. Off, every note has the sound chosen "
            "here.")
      .readOnlyProperty("status", &PhSoundFontPlayerNode::status);
}

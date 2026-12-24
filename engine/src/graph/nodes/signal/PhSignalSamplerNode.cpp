#include "graph/nodes/signal/PhSignalSamplerNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "resource/audio/PhSampleZoneResource.hpp"
#include "resource/audio/PhSampledInstrumentResource.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <utility>

namespace {

class SamplerProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhSampleMap> _map;
  PhAudioSampler _sampler;
  PhAudioGlide _volume;

public:
  explicit SamplerProcessor(std::shared_ptr<const PhSampleMap> map)
      : _map(std::move(map)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampler.prepare(_map, setup.sampleRate);
    _volume.prepare(0.01, setup.sampleRate);
  }

  void reset() override { _sampler.silence(); }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<SamplerProcessor *>(&previous)) {
      _sampler.takeOver(from->_sampler);
      _volume.takeOver(from->_volume);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 2) {
      for (int c = 0; c < block.outputChannels; ++c)
        std::fill_n(block.output[c], block.frames, 0.0f);
      return;
    }
    PhAudioSampler::Settings settings;
    settings.pitch = phParameter(block, 1);
    settings.attack = phParameter(block, 2);
    settings.decay = phParameter(block, 3);
    settings.sustain = phParameter(block, 4);
    settings.release = phParameter(block, 5);
    settings.velocity = phParameter(block, 6);
    settings.bendRange = phParameter(block, 7);
    settings.voices = static_cast<int>(phParameter(block, 8));

    float *left = block.output[0];
    float *right = block.output[1];
    int at = 0;
    const auto renderTo = [&](int end) {
      if (end > at)
        _sampler.render(left + at, right + at, end - at, settings);
      at = std::max(at, end);
    };
    for (const PhAudioEvent &event : block.eventsIn()) {
      renderTo(std::clamp(event.offset, 0, block.frames));
      _sampler.play(event, settings);
    }
    renderTo(block.frames);

    _volume.setTarget(phDecibelsToGain(phParameter(block, 0)));
    for (int f = 0; f < block.frames; ++f) {
      const auto volume = static_cast<float>(_volume.next());
      left[f] *= volume;
      right[f] *= volume;
    }
    for (int c = 2; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

template <typename T> void mix(uint64_t &seed, const T &value) {
  seed ^=
      std::hash<T>{}(value) + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
}

} // namespace

struct PhSignalSamplerNode::Impl {
  std::vector<std::shared_ptr<PhAudioClipResource>> clips;
  int firstKey = 36; // C2: where the pads of a drum machine begin
  int keyStep = 1;
  bool fillKeys = false;
  PhSamplePlay play = PhSamplePlay::ToTheEnd;
  std::vector<std::shared_ptr<PhSampleZoneResource>> zones;
  PhRef<PhSampledInstrumentResource> instrument;

  // The last map, and what it was made of: an edit elsewhere in the patch is
  // not one here.
  std::shared_ptr<const PhSampleMap> made;
  uint64_t madeOf = 0;

  // A place for each clip, those with none being places with no sound.
  void layOut(std::vector<PhSampleZone> &out) const {
    const int count = static_cast<int>(clips.size());
    for (int i = 0; i < count; ++i) {
      const int key = firstKey + i * keyStep;
      if (key > 127)
        break;
      if (!clips[static_cast<size_t>(i)])
        continue;
      PhSampleZone zone;
      zone.clip = clips[static_cast<size_t>(i)]->clip();
      zone.rootKey = zone.lowKey = zone.highKey = key;
      zone.play = play;
      if (fillKeys) {
        // Half way to its neighbours.
        zone.lowKey = i == 0 ? 0 : key - (keyStep - 1) / 2;
        zone.highKey = i == count - 1 ? 127 : std::min(key + keyStep / 2, 127);
      }
      out.push_back(std::move(zone));
    }
  }
};

PhSignalSamplerNode::PhSignalSamplerNode()
    : PhSignalSettingsNode(
          "Sampler", {0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.1f, 1.0f, 2.0f, 32.0f}),
      _impl(std::make_unique<Impl>()) {
  addEventInput("notes");
  addSignalOutput("out");
}

PhSignalSamplerNode::~PhSignalSamplerNode() = default;

const std::vector<std::shared_ptr<PhAudioClipResource>> &
PhSignalSamplerNode::clips() const {
  return _impl->clips;
}
void PhSignalSamplerNode::setClips(
    const std::vector<std::shared_ptr<PhAudioClipResource>> &clips) {
  _impl->clips = clips;
  notifyPropertyChanged("clips");
}
const std::vector<std::shared_ptr<PhSampleZoneResource>> &
PhSignalSamplerNode::zones() const {
  return _impl->zones;
}
void PhSignalSamplerNode::setZones(
    const std::vector<std::shared_ptr<PhSampleZoneResource>> &zones) {
  _impl->zones = zones;
  notifyPropertyChanged("zones");
}
PhRef<PhSampledInstrumentResource> PhSignalSamplerNode::instrument() const {
  return _impl->instrument;
}
void PhSignalSamplerNode::setInstrument(
    PhRef<PhSampledInstrumentResource> instrument) {
  _impl->instrument = std::move(instrument);
  notifyPropertyChanged("instrument");
}

int PhSignalSamplerNode::firstKey() const { return _impl->firstKey; }
void PhSignalSamplerNode::setFirstKey(int key) {
  _impl->firstKey = std::clamp(key, 0, 127);
  notifyPropertyChanged("firstKey");
}
int PhSignalSamplerNode::keyStep() const { return _impl->keyStep; }
void PhSignalSamplerNode::setKeyStep(int keys) {
  _impl->keyStep = std::clamp(keys, 1, 127);
  notifyPropertyChanged("keyStep");
}
bool PhSignalSamplerNode::fillKeys() const { return _impl->fillKeys; }
void PhSignalSamplerNode::setFillKeys(bool fill) {
  _impl->fillKeys = fill;
  notifyPropertyChanged("fillKeys");
}
PhSamplePlay PhSignalSamplerNode::play() const { return _impl->play; }
void PhSignalSamplerNode::setPlay(PhSamplePlay play) {
  _impl->play = play;
  notifyPropertyChanged("play");
}

uint64_t PhSignalSamplerNode::processorSignature() const {
  uint64_t seed = 1;
  const auto instrument = _impl->instrument.shared();
  mix(seed, instrument ? instrument->map().get() : nullptr);
  const auto add = [&](const PhSampleZone &zone) {
    mix(seed, zone.clip.get());
    for (const int value :
         {zone.lowKey, zone.highKey, zone.rootKey, zone.lowVelocity,
          zone.highVelocity, static_cast<int>(zone.play), zone.group,
          zone.offBy, zone.turns, zone.turn})
      mix(seed, value);
    for (const float value : {zone.keyTrack, zone.tune, zone.volume, zone.pan})
      mix(seed, value);
    for (const int64_t value :
         {zone.start, zone.end, zone.loopStart, zone.loopEnd})
      mix(seed, value);
  };
  for (const auto &zone : _impl->zones)
    if (zone)
      add(zone->zone());
  std::vector<PhSampleZone> laid;
  _impl->layOut(laid);
  std::ranges::for_each(laid, add);
  return seed;
}

std::shared_ptr<const PhSampleMap> PhSignalSamplerNode::map() const {
  const auto instrument = _impl->instrument.shared();
  const auto played = instrument ? instrument->map() : nullptr;
  if (_impl->zones.empty() && _impl->clips.empty())
    return played;
  const uint64_t of = processorSignature();
  if (_impl->made && _impl->madeOf == of)
    return _impl->made;
  auto map = played ? std::make_shared<PhSampleMap>(*played)
                    : std::make_shared<PhSampleMap>();
  for (const auto &zone : _impl->zones)
    if (zone)
      map->zones.push_back(zone->zone());
  _impl->layOut(map->zones);
  _impl->madeOf = of;
  _impl->made = std::move(map);
  return _impl->made;
}

std::unique_ptr<PhAudioProcessor>
PhSignalSamplerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<SamplerProcessor>(map());
}

PhDiagnostic PhSignalSamplerNode::status() const {
  if (const auto instrument = _impl->instrument.shared())
    if (PhDiagnostic told = instrument->status();
        told.severity != PhSeverity::Ok)
      return told;
  const int past =
      std::max(0, static_cast<int>(_impl->clips.size()) -
                      ((127 - _impl->firstKey) / _impl->keyStep + 1));
  if (past > 0)
    return PhDiagnostic::warning(std::format(
        "There are no keys left for the last {} of its clips.", past));
  if (!_impl->instrument.shared() && _impl->zones.empty() &&
      _impl->clips.empty())
    return PhDiagnostic::info(
        "Nothing to play: give it Clips, Zones or an Instrument.");
  return PhDiagnostic::ok("");
}

PH_REGISTRATION {
  using N = PhSignalSamplerNode;
  PhType<N>("SignalSamplerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::Label, "Sampler")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays the notes with recordings, another for each key: the "
                "pads of a drum kit, spoken words, an instrument. Takes clips "
                "as they are, Sample Zones for more to set, and .sfz files.")
      .property("clips", &N::clips, &N::setClips)
      .meta(PhMeta::Description,
            "Audio clips, each on a key of its own from First Key up.")
      .property("firstKey", &N::firstKey, &N::setFirstKey)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description,
            "The key of the first clip. 36 is C2, where the pads of most drum "
            "machines begin, and 60 is C4, middle C.")
      .property("keyStep", &N::keyStep, &N::setKeyStep)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description,
            "How many keys it is from one clip to the next: 12 for an "
            "instrument recorded once an octave.")
      .property("fillKeys", &N::fillKeys, &N::setFillKeys)
      .meta(PhMeta::Description,
            "The keys without a clip have the nearest one, higher or lower "
            "than it was recorded.")
      .property("play", &N::play, &N::setPlay)
      .meta(PhMeta::Description,
            "How the clips are played. To The End: all of it, as a drum. While "
            "Held: until the key is let go of. Loop: over and over, until the "
            "key is let go of.")
      .property("zones", &N::zones, &N::setZones)
      .meta(PhMeta::Description,
            "Sample Zone assets: a recording each, with its keys, its "
            "loudness, its loop and what cuts it short.")
      .property("instrument", &N::instrument, &N::setInstrument)
      .meta(PhMeta::Description, "A Sampled Instrument asset (.sfz).")
      .property("volume", &N::volume, &N::setVolume)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("pitch", &N::pitch, &N::setPitch)
      .meta(PhMeta::Unit, "st")
      .meta(PhMeta::Min, -48.0)
      .meta(PhMeta::Max, 48.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much higher all of it is, what sounds now as well.")
      .property("attack", &N::attack, &N::setAttack)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How long a note takes to be as loud as it gets. An instrument "
            "that says so itself has its own, here and below.")
      .property("decay", &N::decay, &N::setDecay)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How long it then takes down to Sustain.")
      .property("sustain", &N::sustain, &N::setSustain)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How loud it stays while it is held.")
      .property("release", &N::release, &N::setRelease)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How long it takes to die away once it is let go of.")
      .property("velocity", &N::velocity, &N::setVelocity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much louder a note is for being played harder. 0 is not at "
            "all.")
      .property("bendRange", &N::bendRange, &N::setBendRange)
      .meta(PhMeta::Unit, "st")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 96.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "How far the pitch wheel bends a note.")
      .property("voices", &N::voices, &N::setVoices)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhAudioSampler::kMostVoices)
      .meta(PhMeta::Description,
            "How many recordings may sound at once. Then the oldest gives "
            "way: 1 is one at a time.")
      .readOnlyProperty("status", &N::status);
}

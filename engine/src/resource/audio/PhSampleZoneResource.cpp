#include "resource/audio/PhSampleZoneResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

struct PhSampleZoneResource::Impl {
  PhRef<PhAudioClipResource> clip;
  int lowKey = 60;
  int highKey = 60;
  int rootKey = 60;
  bool pitched = true;
  float tune = 0.0f;
  float lowVelocity = 0.0f;
  float highVelocity = 1.0f;
  float volume = 0.0f;
  float pan = 0.0f;
  PhSamplePlay play = PhSamplePlay::ToTheEnd;
  float start = 0.0f;
  float end = 0.0f;
  float loopStart = 0.0f;
  float loopEnd = 0.0f;
  int group = 0;
  int offBy = 0;
  int turns = 1;
  int turn = 1;
};

PhSampleZoneResource::PhSampleZoneResource()
    : _impl(std::make_unique<Impl>()) {}

PhSampleZoneResource::~PhSampleZoneResource() = default;

PhRef<PhAudioClipResource> PhSampleZoneResource::clip() const {
  return _impl->clip;
}
void PhSampleZoneResource::setClip(PhRef<PhAudioClipResource> clip) {
  _impl->clip = std::move(clip);
  notifyPropertyChanged("clip");
}

#define PH_SAMPLE_FIELD(Type, Get, Set, fixed)                                 \
  Type PhSampleZoneResource::Get() const { return _impl->Get; }                \
  void PhSampleZoneResource::Set(Type value) {                                 \
    const Type held = fixed;                                                   \
    if (_impl->Get == held)                                                    \
      return;                                                                  \
    _impl->Get = held;                                                         \
    notifyPropertyChanged(#Get);                                               \
  }
PH_SAMPLE_FIELD(int, lowKey, setLowKey, std::clamp(value, 0, 127))
PH_SAMPLE_FIELD(int, highKey, setHighKey, std::clamp(value, 0, 127))
PH_SAMPLE_FIELD(int, rootKey, setRootKey, std::clamp(value, 0, 127))
PH_SAMPLE_FIELD(bool, pitched, setPitched, value)
PH_SAMPLE_FIELD(float, tune, setTune, std::clamp(value, -96.0f, 96.0f))
PH_SAMPLE_FIELD(float, lowVelocity, setLowVelocity,
                std::clamp(value, 0.0f, 1.0f))
PH_SAMPLE_FIELD(float, highVelocity, setHighVelocity,
                std::clamp(value, 0.0f, 1.0f))
PH_SAMPLE_FIELD(float, volume, setVolume, std::clamp(value, -60.0f, 24.0f))
PH_SAMPLE_FIELD(float, pan, setPan, std::clamp(value, -1.0f, 1.0f))
PH_SAMPLE_FIELD(PhSamplePlay, play, setPlay, value)
PH_SAMPLE_FIELD(float, start, setStart, std::clamp(value, 0.0f, 1e6f))
PH_SAMPLE_FIELD(float, end, setEnd, std::clamp(value, 0.0f, 1e6f))
PH_SAMPLE_FIELD(float, loopStart, setLoopStart, std::clamp(value, 0.0f, 1e6f))
PH_SAMPLE_FIELD(float, loopEnd, setLoopEnd, std::clamp(value, 0.0f, 1e6f))
PH_SAMPLE_FIELD(int, group, setGroup, std::max(value, 0))
PH_SAMPLE_FIELD(int, offBy, setOffBy, std::max(value, 0))
PH_SAMPLE_FIELD(int, turns, setTurns, std::clamp(value, 1, 100))
PH_SAMPLE_FIELD(int, turn, setTurn, std::clamp(value, 1, 100))
#undef PH_SAMPLE_FIELD

bool PhSampleZoneResource::loops() const {
  return play() == PhSamplePlay::Loop || play() == PhSamplePlay::LoopWhileHeld;
}

PhSampleZone PhSampleZoneResource::zone() const {
  PhSampleZone zone;
  if (const auto clip = _impl->clip.shared())
    zone.clip = clip->clip();
  // Whichever way round they are.
  std::tie(zone.lowKey, zone.highKey) =
      std::minmax({_impl->lowKey, _impl->highKey});
  zone.rootKey = _impl->rootKey;
  zone.keyTrack = _impl->pitched ? 1.0f : 0.0f;
  zone.tune = _impl->tune;
  const auto seven = [](float velocity) {
    return static_cast<int>(std::lround(velocity * 127.0f));
  };
  std::tie(zone.lowVelocity, zone.highVelocity) =
      std::minmax({seven(_impl->lowVelocity), seven(_impl->highVelocity)});
  zone.volume = _impl->volume;
  zone.pan = _impl->pan;
  zone.play = _impl->play;
  const double rate = zone.clip ? zone.clip->sampleRate() : 0;
  const auto frames = [&](float seconds) {
    return static_cast<int64_t>(std::llround(seconds * rate));
  };
  zone.start = frames(_impl->start);
  zone.end = frames(_impl->end);
  zone.loopStart = frames(_impl->loopStart);
  zone.loopEnd = frames(_impl->loopEnd);
  zone.group = _impl->group;
  zone.offBy = _impl->offBy;
  zone.turns = _impl->turns;
  zone.turn = std::min(_impl->turn, _impl->turns);
  return zone;
}

PH_REGISTRATION {
  PhEnum<PhSamplePlay>("SamplePlay")
      .module("Audio")
      .value("WhileHeld", PhSamplePlay::WhileHeld)
      .value("ToTheEnd", PhSamplePlay::ToTheEnd)
      .value("Loop", PhSamplePlay::Loop)
      .value("LoopWhileHeld", PhSamplePlay::LoopWhileHeld);

  using R = PhSampleZoneResource;
  PhType<R>("SampleZoneResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Label, "Sample Zone")
      .typeMeta(PhMeta::Description,
                "A recording and the keys it is for: one pad of a drum kit, "
                "or a part of an instrument. For a Sampler.")
      .property("clip", &R::clip, &R::setClip)
      .meta(PhMeta::Description, "The recording.")
      .property("lowKey", &R::lowKey, &R::setLowKey)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description,
            "The lowest key it is for. 60 is C4, middle C.")
      .property("highKey", &R::highKey, &R::setHighKey)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description, "The highest key it is for.")
      .property("rootKey", &R::rootKey, &R::setRootKey)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::EditorVisibleWhen, "pitched")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "The key it is heard at as it was recorded. Other keys are higher "
            "or lower by as much as they are from it.")
      .property("pitched", &R::pitched, &R::setPitched)
      .meta(PhMeta::Description, "Off, every key plays it as it was recorded.")
      .property("tune", &R::tune, &R::setTune)
      .meta(PhMeta::Unit, "st")
      .meta(PhMeta::Min, -96.0)
      .meta(PhMeta::Max, 96.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How much higher it is.")
      .property("lowVelocity", &R::lowVelocity, &R::setLowVelocity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How hard a note has to be at least for it to be this one.")
      .property("highVelocity", &R::highVelocity, &R::setHighVelocity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "And at most.")
      .property("volume", &R::volume, &R::setVolume)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("pan", &R::pan, &R::setPan)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "-1 is left and 1 is right.")
      .property("play", &R::play, &R::setPlay)
      .meta(PhMeta::Description,
            "While Held: until the key is let go of. To The End: all of it, "
            "as a drum. Loop: round its loop, dying away once the key is let "
            "go of. Loop While Held: round its loop, and then on to its end.")
      .property("start", &R::start, &R::setStart)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "Where in the recording it begins.")
      .property("end", &R::end, &R::setEnd)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Where it ends. 0 is the end of the recording.")
      .readOnlyProperty("loops", &R::loops)
      .meta(PhMeta::EditorVisible, false)
      .property("loopStart", &R::loopStart, &R::setLoopStart)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "loops")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description, "Where the loop goes back to.")
      .property("loopEnd", &R::loopEnd, &R::setLoopEnd)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "loops")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "Where the loop goes back from. 0 is where it ends.")
      .property("group", &R::group, &R::setGroup)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "A number for those that Off By of another names. 0 is none.")
      .property("offBy", &R::offBy, &R::setOffBy)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "It is cut short when one of this group is played: an open hi-hat "
            "by a closed one.")
      .property("turns", &R::turns, &R::setTurns)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "How many zones of these keys take turns, so that a note played "
            "again is not the same sound.")
      .property("turn", &R::turn, &R::setTurn)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description, "Which of them this is.");
}

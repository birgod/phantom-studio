#include "scene/3d/components/PhCopyAnimationComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/animation/PhAnimationResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace {

// A number from 0 to 1 that is each copy's own, another for each `use`.
double drawn(int seed, uint32_t number, uint32_t use) {
  uint64_t state = (uint64_t(static_cast<uint32_t>(seed)) << 32 | number) +
                   0x9e3779b97f4a7c15ull * (use + 1);
  state = (state ^ state >> 30) * 0xbf58476d1ce4e5b9ull;
  state = (state ^ state >> 27) * 0x94d049bb133111ebull;
  return static_cast<double>((state ^ state >> 31) >> 11) * 0x1.0p-53;
}

} // namespace

struct PhCopyAnimationComponent3d::Impl {
  std::vector<Animation> clips;
  PhCopyClipChoice choice = PhCopyClipChoice::InTurn;
  bool playing = true;
  PhVector2f speed{1.0f, 1.0f};
  float spread = 1.0f;
  int seed = 0;
  double time = 0.0;
};

PhCopyAnimationComponent3d::PhCopyAnimationComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhCopyAnimationComponent3d::~PhCopyAnimationComponent3d() = default;

std::vector<PhCopyAnimationComponent3d::Animation>
PhCopyAnimationComponent3d::clips() const {
  return _impl->clips;
}
void PhCopyAnimationComponent3d::setClips(std::vector<Animation> clips) {
  if (_impl->clips == clips)
    return;
  _impl->clips = std::move(clips);
  notifyPropertyChanged("clips");
}

PhCopyClipChoice PhCopyAnimationComponent3d::choice() const {
  return _impl->choice;
}
void PhCopyAnimationComponent3d::setChoice(PhCopyClipChoice choice) {
  if (_impl->choice == choice)
    return;
  _impl->choice = choice;
  notifyPropertyChanged("choice");
}

bool PhCopyAnimationComponent3d::isPlaying() const { return _impl->playing; }
void PhCopyAnimationComponent3d::setPlaying(bool playing) {
  if (_impl->playing == playing)
    return;
  _impl->playing = playing;
  notifyPropertyChanged("playing");
}

PhVector2f PhCopyAnimationComponent3d::speed() const { return _impl->speed; }
void PhCopyAnimationComponent3d::setSpeed(const PhVector2f &range) {
  if (_impl->speed == range || !std::isfinite(range.x() + range.y()))
    return;
  _impl->speed = range;
  notifyPropertyChanged("speed");
}

float PhCopyAnimationComponent3d::spread() const { return _impl->spread; }
void PhCopyAnimationComponent3d::setSpread(float share) {
  share = std::isfinite(share) ? std::clamp(share, 0.0f, 1.0f) : 1.0f;
  if (_impl->spread == share)
    return;
  _impl->spread = share;
  notifyPropertyChanged("spread");
}

int PhCopyAnimationComponent3d::seed() const { return _impl->seed; }
void PhCopyAnimationComponent3d::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

double PhCopyAnimationComponent3d::time() const { return _impl->time; }
void PhCopyAnimationComponent3d::setTime(double seconds) {
  if (std::isfinite(seconds))
    _impl->time = seconds;
}

PhDiagnostic PhCopyAnimationComponent3d::status() const {
  const auto *copies =
      node() ? node()->getEnabledComponent<PhMeshCopiesComponent3d>() : nullptr;
  if (!copies)
    return PhDiagnostic::info("Add a Mesh Copies beside it.");
  switch (copies->posing()) {
  case PhCopyPosing::None:
    return PhDiagnostic::info("Waiting for the copies.");
  case PhCopyPosing::NoModel:
    return PhDiagnostic::info("Choose the node with the models to copy as the "
                              "Mesh Copies' Shapes.");
  case PhCopyPosing::NoClips:
    return PhDiagnostic::info("Choose the clips, or have a model with an "
                              "Animation copied.");
  case PhCopyPosing::NothingMoves:
    return PhDiagnostic::warning(
        "The clips move nothing the models have: they are of others.");
  case PhCopyPosing::Failed:
    return PhDiagnostic::error(
        "The GPU could not bend them: there are too many, or too many joints.");
  case PhCopyPosing::Posed:
    break;
  }
  const size_t clips = copies->posedClips().size();
  return PhDiagnostic::ok(std::format("{} copies play {} {}.",
                                      copies->copyCount(), clips,
                                      clips == 1 ? "clip" : "clips"));
}

std::vector<PhCopyPoser3d::Clip> PhCopyAnimationComponent3d::clipsFor(
    const std::vector<Named> &ofTheModel) const {
  std::vector<Clip> clips;
  for (const Animation &animation : _impl->clips) {
    if (!animation)
      continue;
    if (!animation->isLoaded())
      animation->load();
    for (Clip &clip : animation->allClips())
      if (clip && std::ranges::find(clips, clip) == clips.end())
        clips.push_back(std::move(clip));
  }
  if (clips.empty())
    for (const Named &own : ofTheModel)
      clips.push_back(own.clip);
  return clips;
}

PhPoseMix
PhCopyAnimationComponent3d::mixOf(uint32_t number,
                                  std::span<const PhPosedClip> clips) const {
  const Impl &d = *_impl;
  PhPoseMix mix{};
  if (clips.empty())
    return mix;
  const auto count = static_cast<uint32_t>(clips.size());
  PhPosePlay &play = mix[0];
  play.clip =
      d.choice == PhCopyClipChoice::InTurn
          ? number % count
          : std::min(static_cast<uint32_t>(drawn(d.seed, number, 0) * count),
                     count - 1);
  play.weight = 1.0f;
  if (const double length = clips[play.clip].length; length > 0.0) {
    const double through =
        d.time *
            std::lerp(double(d.speed.x()), double(d.speed.y()),
                      drawn(d.seed, number, 1)) /
            length +
        d.spread * drawn(d.seed, number, 2);
    play.time = (through - std::floor(through)) * length;
  }
  return mix;
}

void PhCopyAnimationComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->time = 0.0;
}

void PhCopyAnimationComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  if (_impl->playing)
    _impl->time += deltaTime;
}

PH_REGISTRATION {
  using C = PhCopyAnimationComponent3d;
  PhEnum<PhCopyClipChoice>("CopyClipChoice")
      .module("Scene3d")
      .value("InTurn", PhCopyClipChoice::InTurn)
      .value("Random", PhCopyClipChoice::Random);

  PhType<C>("CopyAnimationComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshCopiesComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Has each copy of the Mesh Copies beside it play animation by "
                "itself, out of step with the others: an audience, a flock. "
                "For copies that walk about there is the Crowd.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient)
      .property("clips", &C::clips, &C::setClips)
      .meta(PhMeta::Description,
            "What they play, each one of these. With none, what the Animation "
            "of the model they are copies of can play.")
      .property("choice", &C::choice, &C::setChoice)
      .meta(PhMeta::Description,
            "Which of the clips each plays: one after the other, or at random "
            "by the seed.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Description, "Goes on while the scene plays.")
      .property("speed", &C::speed, &C::setSpeed)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast each plays: a random factor between the two. Below 0 it "
            "plays backwards.")
      .property("spread", &C::spread, &C::setSpread)
      .meta(PhMeta::Label, "Out of Step")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far apart in the clip they are: 0 has all of them move as "
            "one, 1 has each anywhere in it.")
      .property("seed", &C::seed, &C::setSeed)
      .meta(PhMeta::Description,
            "What each draws follows from: the same seed is the same every "
            "time.")
      .property("time", &C::time, &C::setTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How long they have played for.");
}

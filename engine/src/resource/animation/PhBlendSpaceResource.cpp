#include "resource/animation/PhBlendSpaceResource.hpp"

#include "animation/PhBlendSpace.hpp"
#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <memory>
#include <utility>

namespace {

PhAnimationMix::Clip clipOf(const PhBlendSpacePoint &point) {
  const auto resource = point.clip.shared();
  if (!resource)
    return nullptr;
  if (!resource->isLoaded())
    resource->load();
  return resource->clip();
}

} // namespace

bool PhBlendSpacePoint::operator==(const PhBlendSpacePoint &other) const {
  return clip.shared() == other.clip.shared() && position == other.position;
}

PhBlendSpaceResource::PhBlendSpaceResource()
    : _points(std::make_shared<const std::vector<PhBlendSpacePoint>>()) {}

PhBlendSpaceResource::~PhBlendSpaceResource() = default;

void PhBlendSpaceResource::setPoints(std::vector<PhBlendSpacePoint> points) {
  if (points == *_points.get())
    return;
  _points.set(std::make_shared<const std::vector<PhBlendSpacePoint>>(
      std::move(points)));
  markDirty();
  notifyPropertyChanged("points");
}

PhAnimationMix PhBlendSpaceResource::mixAt(const PhVector2f &position) const {
  std::vector<PhAnimationMix::Part> parts;
  std::vector<PhVector2f> places;
  for (const auto points = _points.get();
       const PhBlendSpacePoint &point : *points)
    if (auto clip = clipOf(point)) {
      parts.push_back({std::move(clip), 0.0});
      places.push_back(point.position);
    }
  const std::vector<double> weights = phBlendWeights(places, position);
  for (size_t i = 0; i < parts.size(); ++i)
    parts[i].weight = weights[i];
  return PhAnimationMix(std::move(parts));
}

std::vector<PhAnimationMix::Clip> PhBlendSpaceResource::allClips() const {
  std::vector<PhAnimationMix::Clip> clips;
  for (const auto points = _points.get();
       const PhBlendSpacePoint &point : *points)
    if (auto clip = clipOf(point))
      clips.push_back(std::move(clip));
  return clips;
}

PH_REGISTRATION {
  PhType<PhBlendSpacePoint>("BlendSpacePoint")
      .module("Resource")
      .typeMeta(PhMeta::Description,
                "A clip of a Blend Space, and the place where it alone is "
                "seen.")
      .constructor<>()
      .property("clip", &PhBlendSpacePoint::clip)
      .meta(PhMeta::NewAsset, "AnimationClipResource")
      .property("position", &PhBlendSpacePoint::position)
      .meta(PhMeta::Description,
            "In whatever the Animation is told its `blendPosition` in: a speed "
            "in metres a second, a direction.");
}

PH_REGISTRATION {
  PhType<PhBlendSpaceResource>("BlendSpaceResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Animation")
      .typeMeta(PhMeta::Description,
                "Clips at places, with everything between them a mix of those "
                "around: an idle, a walk and a run make every speed. An "
                "Animation plays it as a clip, at its `blendPosition`.")
      .constructor<>()
      .base<PhAnimationResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::AssetIcon, "vector-triangle")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .property("points", &PhBlendSpaceResource::points,
                &PhBlendSpaceResource::setPoints)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description,
            "They play in step, so each should begin at the same point of its "
            "stride. On a line, leave one of the two numbers at 0.");
}

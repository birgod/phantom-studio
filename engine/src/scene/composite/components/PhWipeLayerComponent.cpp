#include "scene/composite/components/PhWipeLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <cmath>

PhWipeLayerComponent::PhWipeLayerComponent() = default;
PhWipeLayerComponent::~PhWipeLayerComponent() = default;

void PhWipeLayerComponent::setKind(Kind kind) {
  if (_kind == kind)
    return;
  _kind = kind;
  notifyPropertyChanged("kind");
}
void PhWipeLayerComponent::setProgress(float progress) {
  if (!std::isfinite(progress))
    return;
  progress = std::clamp(progress, 0.0f, 1.0f);
  if (_progress == progress)
    return;
  _progress = progress;
  notifyPropertyChanged("progress");
}
void PhWipeLayerComponent::setLeaving(bool leaving) {
  if (_leaving == leaving)
    return;
  _leaving = leaving;
  notifyPropertyChanged("leaving");
}
void PhWipeLayerComponent::setAngle(float degrees) {
  if (!std::isfinite(degrees) || _angle == degrees)
    return;
  _angle = degrees;
  notifyPropertyChanged("angle");
}
void PhWipeLayerComponent::setSoftness(float softness) {
  if (!std::isfinite(softness))
    return;
  softness = std::clamp(softness, 0.0f, 1.0f);
  if (_softness == softness)
    return;
  _softness = softness;
  notifyPropertyChanged("softness");
}
void PhWipeLayerComponent::setBands(int bands) {
  bands = std::clamp(bands, 1, 1000);
  if (_bands == bands)
    return;
  _bands = bands;
  notifyPropertyChanged("bands");
}
void PhWipeLayerComponent::setReverse(bool reverse) {
  if (_reverse == reverse)
    return;
  _reverse = reverse;
  notifyPropertyChanged("reverse");
}

bool PhWipeLayerComponent::drawsAsOne() const {
  // The opacity of a layer with others in it is theirs only in one picture:
  // that must not come and go.
  const PhLayer *on = layer();
  return !leavesAll() || (on && (on->childCount() > 0 || on->opacity() < 1.0f));
}

PH_REGISTRATION {
  using Wipe = PhWipeLayerComponent;
  PhType<Wipe>("WipeLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Label, "Wipe")
      .typeMeta(PhMeta::Description,
                "Has an edge go over this layer and all the layers in it, as "
                "one picture, that brings them in or takes them away. Put keys "
                "on its progress. Not for a canvas.")
      .beginEnum<Wipe::Kind>("LayerWipeKind")
      .value("Straight", Wipe::Kind::Straight)
      .value("Middle", Wipe::Kind::Middle)
      .value("Iris", Wipe::Kind::Iris)
      .value("Clock", Wipe::Kind::Clock)
      .endEnum()
      .property("kind", &Wipe::kind, &Wipe::setKind)
      .meta(PhMeta::Description,
            "From one side to the other, from the middle to both sides, as a "
            "circle that opens, or as the hand of a clock goes round.")
      .property("progress", &Wipe::progress, &Wipe::setProgress)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "0 is before the edge has begun, and 1 when it has passed all. Put "
            "keys on this.")
      .property("leaving", &Wipe::leaving, &Wipe::setLeaving)
      .meta(PhMeta::Description, "What the edge has passed is gone.")
      .readOnlyProperty("hasAngle", &Wipe::hasAngle)
      .meta(PhMeta::EditorVisible, false)
      .property("angle", &Wipe::angle, &Wipe::setAngle)
      .meta(PhMeta::EditorVisibleWhen, "hasAngle")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Which way it goes, or where a Clock begins: 0 to the right, 90 "
            "up. It is turned with the layer.")
      .property("softness", &Wipe::softness, &Wipe::setSoftness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the edge is, 1 being all of its way.")
      .property("bands", &Wipe::bands, &Wipe::setBands)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 1000)
      .meta(PhMeta::Description,
            "How many edges go at once, each over its part: blinds, or the "
            "blades of a fan.")
      .property("reverse", &Wipe::reverse, &Wipe::setReverse)
      .meta(
          PhMeta::Description,
          "What would come last comes first: from both sides to the middle, a "
          "circle that closes, a clock that goes backwards.");
}

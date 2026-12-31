#include "scene/3d/components/PhDepthOfFieldComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <utility>

void PhDepthOfFieldComponent3d::setFocusTarget(PhRef<PhNode3d> target) {
  _target = std::move(target);
  notifyPropertyChanged("focusTarget");
}

void PhDepthOfFieldComponent3d::setFocusDistance(float metres) {
  metres = std::max(metres, 0.01f);
  if (_settings.distance == metres)
    return;
  _settings.distance = metres;
  notifyPropertyChanged("focusDistance");
}

void PhDepthOfFieldComponent3d::setAperture(float fNumber) {
  fNumber = std::clamp(fNumber, 0.1f, 64.0f);
  if (_settings.aperture == fNumber)
    return;
  _settings.aperture = fNumber;
  notifyPropertyChanged("aperture");
}

void PhDepthOfFieldComponent3d::setSensorHeight(float millimetres) {
  millimetres = std::clamp(millimetres, 1.0f, 200.0f);
  if (_settings.sensorHeight == millimetres)
    return;
  _settings.sensorHeight = millimetres;
  notifyPropertyChanged("sensorHeight");
}

void PhDepthOfFieldComponent3d::setMaxBlur(float share) {
  share = std::clamp(share, 0.0f, 0.1f);
  if (_settings.maxBlur == share)
    return;
  _settings.maxBlur = share;
  notifyPropertyChanged("maxBlur");
}

void PhDepthOfFieldComponent3d::setBokehAspect(float aspect) {
  aspect = std::clamp(aspect, 0.25f, 4.0f);
  if (_settings.bokehAspect == aspect)
    return;
  _settings.bokehAspect = aspect;
  notifyPropertyChanged("bokehAspect");
}

void PhDepthOfFieldComponent3d::setUseLens(bool use) {
  if (_settings.useLens == use)
    return;
  _settings.useLens = use;
  notifyPropertyChanged("useLens");
}

void PhDepthOfFieldComponent3d::addTo(PhPostEffects &effects) const {
  if (effects.depthOfField)
    return;
  effects.depthOfField = _settings;
  if (const PhNode3d *target = _target.get()) {
    const PhMatrix4f world = target->worldMatrix();
    effects.depthOfField->point =
        PhVector3f(world(0, 3), world(1, 3), world(2, 3));
  }
}

PH_REGISTRATION {
  PhType<PhDepthOfFieldComponent3d>("DepthOfFieldComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Depth of Field")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Blurs what is nearer or further than the focus, in the "
                "pictures of the scene's cameras; the editor's own view stays "
                "sharp. Particles and splats are blurred as what is behind "
                "them is. The first one in the scene is used.")
      .property("focusTarget", &PhDepthOfFieldComponent3d::focusTarget,
                &PhDepthOfFieldComponent3d::setFocusTarget)
      .meta(PhMeta::Description,
            "The node to keep sharp, wherever it goes. Without one it is what "
            "is at the focus distance.")
      .property("focusDistance", &PhDepthOfFieldComponent3d::focusDistance,
                &PhDepthOfFieldComponent3d::setFocusDistance)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far in front of the camera it is sharp, without a focus "
            "target.")
      .property("aperture", &PhDepthOfFieldComponent3d::aperture,
                &PhDepthOfFieldComponent3d::setAperture)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "The f-number: the smaller, the more is blurred.")
      .property("sensorHeight", &PhDepthOfFieldComponent3d::sensorHeight,
                &PhDepthOfFieldComponent3d::setSensorHeight)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Unit, "mm")
      .meta(PhMeta::Description,
            "Of the camera imitated: 24 for a full frame. A larger one blurs "
            "more at the same field of view.")
      .property("maxBlur", &PhDepthOfFieldComponent3d::maxBlur,
                &PhDepthOfFieldComponent3d::setMaxBlur)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 0.1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The furthest a point is spread, as a share of the picture's "
            "height. More takes longer to draw.")
      .property("bokehAspect", &PhDepthOfFieldComponent3d::bokehAspect,
                &PhDepthOfFieldComponent3d::setBokehAspect)
      .meta(PhMeta::Min, 0.25)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How wide a blurred point is for its height. 1 is round; an "
            "anamorphic lens makes it tall, at about 0.5.")
      .property("useLens", &PhDepthOfFieldComponent3d::useLens,
                &PhDepthOfFieldComponent3d::setUseLens)
      .meta(PhMeta::Description,
            "A camera with a measured lens takes the focus distance and the "
            "aperture from that, at where its rings are.");
}

#include "scene/3d/components/PhMotionBlurComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhMotionBlurComponent3d::setShutterAngle(float degrees) {
  degrees = std::clamp(degrees, 0.0f, 360.0f);
  if (_settings.shutterAngle == degrees)
    return;
  _settings.shutterAngle = degrees;
  notifyPropertyChanged("shutterAngle");
}

void PhMotionBlurComponent3d::setMaxBlur(float share) {
  share = std::clamp(share, 0.0f, 0.2f);
  if (_settings.maxBlur == share)
    return;
  _settings.maxBlur = share;
  notifyPropertyChanged("maxBlur");
}

void PhMotionBlurComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.motionBlur)
    effects.motionBlur = _settings;
}

PH_REGISTRATION {
  PhType<PhMotionBlurComponent3d>("MotionBlurComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Motion Blur")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Blurs the pictures of the scene's cameras along the way the "
                "camera moves, turns or zooms, and meshes, their copies, "
                "particles that are meshes and Solids along the way they move "
                "by themselves; the editor's own view stays sharp. How a shape "
                "changes is not blurred, nor are shadows. The first one in the "
                "scene is used.")
      .property("shutterAngle", &PhMotionBlurComponent3d::shutterAngle,
                &PhMotionBlurComponent3d::setShutterAngle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 360)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How long the shutter is open: 180 is half of a frame, as film "
            "cameras have it, 360 all of it.")
      .property("maxBlur", &PhMotionBlurComponent3d::maxBlur,
                &PhMotionBlurComponent3d::setMaxBlur)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 0.2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The longest a point is drawn out, as a share of the picture's "
            "height.");
}

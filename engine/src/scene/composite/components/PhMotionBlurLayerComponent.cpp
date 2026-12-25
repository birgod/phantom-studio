#include "scene/composite/components/PhMotionBlurLayerComponent.hpp"

#include "core/PhVectorPath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Eigen/Geometry>

namespace {

// One not seen for so long, in seconds, was not on its way here.
constexpr double kLongestStep = 0.5;
// Nor was one that went further than this part of its canvas's diagonal in a
// step, when it had not been going as fast before: it was put there, or its
// animation began again.
constexpr float kLongestStart = 0.1f;
constexpr float kFaster = 4.0f;

} // namespace

PhMotionBlurLayerComponent::PhMotionBlurLayerComponent() = default;
PhMotionBlurLayerComponent::~PhMotionBlurLayerComponent() = default;

void PhMotionBlurLayerComponent::setShutterAngle(float degrees) {
  if (!std::isfinite(degrees))
    return;
  degrees = std::clamp(degrees, 0.0f, 360.0f);
  if (_shutterAngle == degrees)
    return;
  _shutterAngle = degrees;
  notifyPropertyChanged("shutterAngle");
}

PhMatrix4f PhMotionBlurLayerComponent::matrixOf(const Pose &before,
                                                const Pose &now, float back) {
  // The shorter way round.
  const float turned = std::remainder(before.rotation - now.rotation, 360.0f);
  const PhVector2f at(now.position + (before.position - now.position) * back);
  const PhVector2f scale(now.scale + (before.scale - now.scale) * back);
  const PhVectorTransform m = PhVectorTransforms::placing(
      {0.0f, 0.0f}, at, now.rotation + turned * back, scale);
  PhMatrix4f made = PhMatrix4f::Identity();
  made(0, 0) = m[0];
  made(1, 0) = m[1];
  made(0, 1) = m[2];
  made(1, 1) = m[3];
  made(0, 3) = m[4];
  made(1, 3) = m[5];
  return made;
}

PhMatrix4f PhMotionBlurLayerComponent::worldAt(float back,
                                               const PhLayer *within) const {
  if (_now.empty() || _now.size() != _before.size())
    return layer() ? layer()->worldMatrix() : PhMatrix4f::Identity();
  back *= std::min(_shutterAngle / 360.0f * _frames, 1.0f);
  PhMatrix4f world = PhMatrix4f::Identity();
  bool isInside = false;
  for (size_t i = 0; i < _now.size(); ++i) {
    isInside = isInside || _now[i].layer == within;
    world = matrixOf(_before[i], _now[i], isInside ? 0.0f : back) * world;
  }
  const PhLayer *in = _now.back().layer->parent();
  return in ? in->worldMatrix() * world : world;
}

void PhMotionBlurLayerComponent::onUpdateContent() {
  const PhScene *scene = layer() ? layer()->scene() : nullptr;
  if (!scene || scene->sceneState() == PhScene::SceneState::Stopped) {
    _now.clear();
    _before.clear();
    _last.reset();
    _frames = _way = 0.0f;
    return;
  }
  const double time = scene->contentTime();
  if (_last == time)
    return;
  Poses now;
  PhVector2f canvas(1920.0f, 1080.0f);
  for (const PhLayer *each = layer(); each; each = each->parent()) {
    if (each != layer() && each->getComponent<PhCanvasLayerComponent>()) {
      canvas = each->size();
      break;
    }
    now.push_back({each, each->position(), each->rotation(), each->scale()});
  }
  const double step = _last ? time - *_last : 0.0;
  _last = time;
  // A picture that is held stays as it is.
  if (scene->sceneState() == PhScene::SceneState::Paused && now == _now)
    return;
  _before = std::exchange(_now, std::move(now));
  _frames = 0.0f;
  const float wayBefore = std::exchange(_way, 0.0f);
  if (step <= 0.0 || step > kLongestStep ||
      !std::ranges::equal(_before, _now, {}, &Pose::layer, &Pose::layer) ||
      _before == _now)
    return;
  PhMatrix4f was = PhMatrix4f::Identity(), is = was;
  for (size_t i = 0; i < _now.size(); ++i) {
    was = matrixOf(_before[i], _now[i], 1.0f) * was;
    is = matrixOf(_before[i], _now[i], 0.0f) * is;
  }
  const PhRectf box = layer()->localBounds();
  for (const float x : {box.min().x(), box.max().x()})
    for (const float y : {box.min().y(), box.max().y()}) {
      const auto along = [&](int row) {
        return (is(row, 0) - was(row, 0)) * x + (is(row, 1) - was(row, 1)) * y +
               is(row, 3) - was(row, 3);
      };
      _way = std::max(_way, std::hypot(along(0), along(1)));
    }
  const float across = std::hypot(canvas.x(), canvas.y());
  if (!std::isfinite(_way) ||
      (_way > across * kLongestStart && _way > wayBefore * kFaster))
    return;
  // A step that took longer than a frame went further than one is open for.
  _frames =
      static_cast<float>(1.0 / std::max(scene->resolvedFps(), 1.0f) / step);
}

PH_REGISTRATION {
  using MotionBlur = PhMotionBlurLayerComponent;
  PhType<MotionBlur>("MotionBlurLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Motion Blur")
      .typeMeta(PhMeta::Description,
                "Blurs this layer and all the layers in it, as one picture, "
                "along the way it moves, turns and grows while the scene "
                "plays. What moves within it stays sharp, unless it has a "
                "Motion Blur of its own. Not for a canvas.")
      .property("shutterAngle", &MotionBlur::shutterAngle,
                &MotionBlur::setShutterAngle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 360)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How long the shutter is open: 180 is half of a frame, as film "
            "cameras have it, 360 all of it.");
}
#include "scene/2d/components/PhViewControllerComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/PhComponentRules.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kMinScale = 0.5f;
constexpr float kMaxScale = 20000.0f;
// Zoom by dragging: the exponent one pixel is worth (about 140 px doubles).
constexpr float kDragZoomSensitivity = 0.005f;
constexpr float kWheelStep = 1.1f;

// Zooms by `factor` keeping the world point under view pixel (x, y) there.
void zoomAbout(PhScene2d &scene, float scale, const PhVector2f &center, float x,
               float y, float factor) {
  const float w = static_cast<float>(scene.getViewportWidth());
  const float h = static_cast<float>(scene.getViewportHeight());
  const float newScale = std::clamp(scale * factor, kMinScale, kMaxScale);
  // The pixel's offset from the middle, in world units at each scale.
  const PhVector2f offset((x - w * 0.5f), (h * 0.5f - y));
  const PhVector2f anchor = center + offset / scale;
  scene.setViewScale(newScale);
  scene.setViewCenter(anchor - offset / newScale);
}
} // namespace

struct PhViewControllerComponent2d::Impl {
  bool panning = false;
  float pressX = 0.0f, pressY = 0.0f;
  float cursorX = -1.0f, cursorY = -1.0f;
  // The view beginGesture saved.
  PhVector2f savedCenter{0.0f, 0.0f};
  float savedScale = 100.0f;
};

PhViewControllerComponent2d::PhViewControllerComponent2d()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhViewControllerComponent2d::~PhViewControllerComponent2d() = default;

PhScene2d *PhViewControllerComponent2d::scene() const {
  auto *node = getNode();
  return node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr;
}

void PhViewControllerComponent2d::onStop() { _impl->panning = false; }

void PhViewControllerComponent2d::beginGesture() {
  if (auto *s = scene()) {
    _impl->savedCenter = s->getViewCenter();
    _impl->savedScale = s->getViewScale();
  }
}

void PhViewControllerComponent2d::panBy(float dxPixels, float dyPixels) {
  auto *s = scene();
  if (!s)
    return;
  // Grabbed: what was under the cursor stays under it (y is down on screen).
  s->setViewScale(_impl->savedScale);
  s->setViewCenter(_impl->savedCenter +
                   PhVector2f(-dxPixels, dyPixels) / _impl->savedScale);
}

void PhViewControllerComponent2d::zoomBy(float dyPixels) {
  auto *s = scene();
  if (!s)
    return;
  // Exponential, so equal drags are equal ratios wherever the drag started.
  zoomAbout(*s, _impl->savedScale, _impl->savedCenter,
            s->getViewportWidth() * 0.5f, s->getViewportHeight() * 0.5f,
            std::exp(-dyPixels * kDragZoomSensitivity));
}

bool PhViewControllerComponent2d::onEvent(const PhEvent &event) {
  auto *s = scene();
  if (!s)
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event)) {
    const bool pan = e->button == PhMouseButtonEvent::Button::Middle ||
                     (e->button == PhMouseButtonEvent::Button::Left &&
                      (e->modifiers & (PhModAlt | PhModShift)));
    if (!pan)
      return false;
    if (e->action == PhMouseButtonEvent::Action::Press) {
      _impl->panning = true;
      _impl->pressX = e->x;
      _impl->pressY = e->y;
      beginGesture();
      return true;
    }
    if (_impl->panning) {
      _impl->panning = false;
      return true;
    }
    return false;
  }
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event)) {
    _impl->cursorX = e->x;
    _impl->cursorY = e->y;
    if (!_impl->panning)
      return false;
    panBy(e->x - _impl->pressX, e->y - _impl->pressY);
    return true;
  }
  if (auto *e = std::get_if<PhMouseScrollEvent>(&event)) {
    using Gesture = PhMouseScrollEvent::Gesture;
    using Source = PhMouseScrollEvent::Source;
    if (e->gesture == Gesture::Scroll && e->source == Source::Touchpad) {
      if (e->dx == 0.0f && e->dy == 0.0f)
        return false;
      s->setViewCenter(s->getViewCenter() +
                       PhVector2f(-e->dx, e->dy) / s->getViewScale());
      return true;
    }
    if (e->dy == 0.0f)
      return false;
    const float factor = e->gesture == Gesture::Zoom
                             ? std::exp(e->dy)
                             : (e->dy > 0.0f ? kWheelStep : 1.0f / kWheelStep);
    // About the cursor, or the middle until the cursor has been seen.
    const bool seen = _impl->cursorX >= 0.0f;
    zoomAbout(*s, s->getViewScale(), s->getViewCenter(),
              seen ? _impl->cursorX : s->getViewportWidth() * 0.5f,
              seen ? _impl->cursorY : s->getViewportHeight() * 0.5f, factor);
    return true;
  }
  return false;
}

PH_REGISTRATION {
  PhType<PhViewControllerComponent2d>("ViewControllerComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::EditorOnly, true)
      .method("beginGesture", &PhViewControllerComponent2d::beginGesture)
      .method("panBy", &PhViewControllerComponent2d::panBy)
      .params({"dxPixels", "dyPixels"})
      .method("zoomBy", &PhViewControllerComponent2d::zoomBy)
      .params({"dyPixels"});
}

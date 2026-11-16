#include "scene/composite/components/PhCanvasControllerLayerComponent.hpp"

#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>

static constexpr float kMinZoom = 0.05f;
static constexpr float kMaxZoom = 32.0f;
// Zoom by dragging: the exponent one pixel is worth (about 140 px doubles).
static constexpr float kDragZoomSensitivity = 0.005f;

// The offset is measured from the viewport centre, so scaling it with the zoom
// is what keeps the centre fixed.
static void zoomAboutCentre(PhSceneComposite &scene, float zoom, float offsetX,
                            float offsetY, float factor) {
  const float newZoom = std::clamp(zoom * factor, kMinZoom, kMaxZoom);
  const float ratio = newZoom / zoom;
  scene.setViewOffset(offsetX * ratio, offsetY * ratio);
  scene.setViewZoom(newZoom);
}

struct PhCanvasControllerLayerComponent::Impl {
  bool inputActive = true;
  bool panning = false;
  float pressX = 0, pressY = 0;
  // The view beginGesture saved.
  float savedZoom = 1.0f;
  float savedOffX = 0, savedOffY = 0;
};

PhCanvasControllerLayerComponent::PhCanvasControllerLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhCanvasControllerLayerComponent::~PhCanvasControllerLayerComponent() = default;

void PhCanvasControllerLayerComponent::setInputActive(bool active) {
  _impl->inputActive = active;
  if (!active)
    _impl->panning = false;
}
bool PhCanvasControllerLayerComponent::isInputActive() const {
  return _impl->inputActive;
}

void PhCanvasControllerLayerComponent::onStop() { _impl->panning = false; }

void PhCanvasControllerLayerComponent::beginGesture() {
  auto *s = sceneComposite();
  if (!s)
    return;
  _impl->savedZoom = s->getViewZoom();
  _impl->savedOffX = s->getViewOffsetX();
  _impl->savedOffY = s->getViewOffsetY();
}

void PhCanvasControllerLayerComponent::panBy(float dxPixels, float dyPixels) {
  auto *s = sceneComposite();
  if (!s)
    return;
  s->setViewZoom(_impl->savedZoom);
  s->setViewOffset(_impl->savedOffX + dxPixels, _impl->savedOffY + dyPixels);
}

void PhCanvasControllerLayerComponent::zoomBy(float dyPixels) {
  auto *s = sceneComposite();
  if (!s)
    return;
  // Exponential, so equal drags are equal ratios wherever the drag started.
  zoomAboutCentre(*s, _impl->savedZoom, _impl->savedOffX, _impl->savedOffY,
                  std::exp(-dyPixels * kDragZoomSensitivity));
}

PhSceneComposite *PhCanvasControllerLayerComponent::sceneComposite() const {
  auto *node = getLayer();
  return node ? static_cast<PhSceneComposite *>(node->getScene()) : nullptr;
}

bool PhCanvasControllerLayerComponent::onEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  if (auto *e = std::get_if<PhMouseScrollEvent>(&event))
    return onMouseScroll(*e);
  return false;
}

bool PhCanvasControllerLayerComponent::onMouseButton(
    const PhMouseButtonEvent &e) {
  if (!_impl->inputActive)
    return false;

  bool isPan = (e.button == PhMouseButtonEvent::Button::Middle) ||
               (e.button == PhMouseButtonEvent::Button::Left &&
                (e.modifiers & (PhModAlt | PhModShift)));
  if (!isPan)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    if (!sceneComposite())
      return false;
    _impl->panning = true;
    _impl->pressX = e.x;
    _impl->pressY = e.y;
    beginGesture();
    return false; // don't consume press (keeps mouse grab logic in view simple)
  }
  if (e.action == PhMouseButtonEvent::Action::Release && _impl->panning) {
    _impl->panning = false;
    return false;
  }
  return false;
}

bool PhCanvasControllerLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  if (!_impl->inputActive || !_impl->panning || !sceneComposite())
    return false;
  panBy(e.x - _impl->pressX, e.y - _impl->pressY);
  return true;
}

bool PhCanvasControllerLayerComponent::onMouseScroll(
    const PhMouseScrollEvent &e) {
  if (!_impl->inputActive)
    return false;
  auto *s = sceneComposite();
  if (!s)
    return false;

  using Gesture = PhMouseScrollEvent::Gesture;
  using Source = PhMouseScrollEvent::Source;

  // A precise two-finger scroll moves the canvas in screen space. Mouse-wheel
  // scroll remains zoom so existing desktop navigation is unchanged.
  if (e.gesture == Gesture::Scroll && e.source == Source::Touchpad) {
    if (e.dx == 0.0f && e.dy == 0.0f)
      return false;
    s->setViewOffset(s->getViewOffsetX() + e.dx, s->getViewOffsetY() + e.dy);
    return true;
  }

  if (e.dy == 0.0f)
    return false;

  // Native pinch values are small incremental scale deltas; preserve their
  // magnitude for smooth zooming. A discrete wheel keeps the existing step.
  const float factor = e.gesture == Gesture::Zoom
                           ? std::exp(e.dy)
                           : (e.dy > 0.0f ? 1.05f : (1.0f / 1.05f));
  zoomAboutCentre(*s, s->getViewZoom(), s->getViewOffsetX(),
                  s->getViewOffsetY(), factor);
  return true;
}

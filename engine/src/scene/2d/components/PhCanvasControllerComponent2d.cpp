#include "PhCanvasControllerComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhScene2d.hpp"
#include <algorithm>
#include <cmath>

struct PhCanvasControllerComponent2d::Impl {
  bool inputActive = true;
  bool panning = false;
  float panStartMouseX = 0, panStartMouseY = 0;
  float panStartOffX = 0, panStartOffY = 0;
};

PhCanvasControllerComponent2d::PhCanvasControllerComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhCanvasControllerComponent2d::~PhCanvasControllerComponent2d() = default;

void PhCanvasControllerComponent2d::setInputActive(bool active) {
  _impl->inputActive = active;
  if (!active)
    _impl->panning = false;
}
bool PhCanvasControllerComponent2d::isInputActive() const {
  return _impl->inputActive;
}

void PhCanvasControllerComponent2d::onStop() { _impl->panning = false; }

PhScene2d *PhCanvasControllerComponent2d::scene2d() const {
  auto *node = getNode();
  return node ? static_cast<PhScene2d *>(node->getScene()) : nullptr;
}

bool PhCanvasControllerComponent2d::onEvent(const PhEvent &event) {
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  if (auto *e = std::get_if<PhMouseScrollEvent>(&event))
    return onMouseScroll(*e);
  return false;
}

bool PhCanvasControllerComponent2d::onMouseButton(const PhMouseButtonEvent &e) {
  if (!_impl->inputActive)
    return false;

  bool isPan = (e.button == PhMouseButtonEvent::Button::Middle) ||
               (e.button == PhMouseButtonEvent::Button::Left &&
                (e.modifiers & (PhModAlt | PhModShift)));
  if (!isPan)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    auto *s = scene2d();
    if (!s)
      return false;
    _impl->panning = true;
    _impl->panStartMouseX = e.x;
    _impl->panStartMouseY = e.y;
    _impl->panStartOffX = s->getViewOffsetX();
    _impl->panStartOffY = s->getViewOffsetY();
    return false; // don't consume press (keeps mouse grab logic in view simple)
  }
  if (e.action == PhMouseButtonEvent::Action::Release && _impl->panning) {
    _impl->panning = false;
    return false;
  }
  return false;
}

bool PhCanvasControllerComponent2d::onMouseMove(const PhMouseMoveEvent &e) {
  if (!_impl->inputActive || !_impl->panning)
    return false;
  auto *s = scene2d();
  if (!s)
    return false;
  float dx = e.x - _impl->panStartMouseX;
  float dy = e.y - _impl->panStartMouseY;
  s->setViewOffset(_impl->panStartOffX + dx, _impl->panStartOffY + dy);
  return true;
}

bool PhCanvasControllerComponent2d::onMouseScroll(const PhMouseScrollEvent &e) {
  if (!_impl->inputActive)
    return false;
  auto *s = scene2d();
  if (!s)
    return false;

  // We don't have mouse position here; zoom around viewport center.
  float delta = e.dy > 0 ? 1.05f : (1.0f / 1.05f);
  float oldZoom = s->getViewZoom();
  float newZoom = std::clamp(oldZoom * delta, 0.05f, 32.0f);
  float ratio = newZoom / oldZoom;
  s->setViewOffset(s->getViewOffsetX() * ratio, s->getViewOffsetY() * ratio);
  s->setViewZoom(newZoom);
  return true;
}

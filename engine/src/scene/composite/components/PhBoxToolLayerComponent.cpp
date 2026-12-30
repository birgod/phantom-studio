#include "scene/composite/components/PhBoxToolLayerComponent.hpp"

#include "core/PhVectorPath.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "render/PhVectorShape2d.hpp"
#include "scene/PhObjectPreset.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhDrawnLayer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerSnapLines.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

static constexpr float kSnapReachPx = 10.0f;
static constexpr float kDragPx = 3.0f; // a press that goes less far is a click
static constexpr float kPointPx = 6.0f;
static constexpr float kLineWidthPx = 1.5f;
static constexpr float kBoxWidthPx = 1.0f;
static constexpr float kOutlineTolerancePx = 0.25f;

static const PhColor kLineColor{0.2f, 0.9f, 0.6f, 0.9f};
static const PhColor kBoxColor{0.2f, 0.9f, 0.6f, 0.5f};
static const PhColor kPointColor{0.2f, 0.9f, 0.6f, 1.0f};

namespace {

using Makes = PhBoxToolLayerComponent::Makes;
using Kind = PhShapeLayerComponent::Kind;
using PhVectorTransforms::moved;

Kind kindOf(Makes makes) {
  switch (makes) {
  case Makes::Ellipse:
    return Kind::Ellipse;
  case Makes::Polygon:
    return Kind::Polygon;
  case Makes::Star:
    return Kind::Star;
  case Makes::Rectangle:
  case Makes::Text:
    break;
  }
  return Kind::Rectangle;
}

const char *nameOf(Makes makes) {
  switch (makes) {
  case Makes::Rectangle:
    return "Rectangle";
  case Makes::Ellipse:
    return "Ellipse";
  case Makes::Polygon:
    return "Polygon";
  case Makes::Star:
    return "Star";
  case Makes::Text:
    break;
  }
  return "Text";
}

struct Box {
  PhVector2f least;
  PhVector2f most;

  static Box around(const PhVector2f &a, const PhVector2f &b) {
    return {{std::min(a.x(), b.x()), std::min(a.y(), b.y())},
            {std::max(a.x(), b.x()), std::max(a.y(), b.y())}};
  }
  PhVector2f size() const { return most - least; }
  PhVector2f middle() const { return (least + most) * 0.5f; }
};

} // namespace

struct PhBoxToolLayerComponent::Impl {
  Makes makes = Makes::Rectangle;
  std::atomic<bool> held{false};
  bool dragged = false;
  PhVector2f pressedAt; // in the view
  PhVector2f from;      // in the world
  Drawn drawn;

  struct Mouse {
    PhVector2f at;
    uint32_t modifiers = 0;
  };
  std::optional<Mouse> mouse; // while it is over the view

  // What the box is shown with, on no layer.
  PhShapeLayerComponent sample;
  PhPrimitiveBatch batch;

  // Where a corner goes, in the world: on what is near, else on a whole pixel.
  static PhVector2f target(const PhSceneComposite &scene, const Mouse &by) {
    const PhVector2f world = scene.viewportToWorld(by.at.x(), by.at.y());
    if (by.modifiers & PhModCtrl)
      return world;
    PhVector2f at = phSnapToLayerLines(scene, {}, world, kSnapReachPx);
    if (at.x() == world.x())
      at.x() = std::round(world.x());
    if (at.y() == world.y())
      at.y() = std::round(world.y());
    return at;
  }

  // The one that is held, in the world.
  Box box(const PhSceneComposite &scene) const {
    PhVector2f way(target(scene, *mouse) - from);
    if (makes == Makes::Text)
      return Box::around(from, from + way);
    if (mouse->modifiers & PhModShift) {
      const float side = std::max(std::abs(way.x()), std::abs(way.y()));
      way = {std::copysign(side, way.x()), std::copysign(side, way.y())};
    }
    return Box::around(mouse->modifiers & PhModAlt ? PhVector2f(from - way)
                                                   : from,
                       from + way);
  }
};

PhBoxToolLayerComponent::PhBoxToolLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhBoxToolLayerComponent::~PhBoxToolLayerComponent() = default;

PhBoxToolLayerComponent::Makes PhBoxToolLayerComponent::makes() const {
  return _impl->makes;
}
void PhBoxToolLayerComponent::setMakes(Makes makes) {
  cancel();
  _impl->makes = makes;
  _impl->sample.setKind(kindOf(makes));
}

bool PhBoxToolLayerComponent::isDragging() const { return _impl->held; }

void PhBoxToolLayerComponent::cancel() { _impl->held = false; }

void PhBoxToolLayerComponent::leave() {
  if (!_impl->held)
    _impl->mouse.reset();
}

PhBoxToolLayerComponent::Drawn PhBoxToolLayerComponent::takeDrawn() {
  return std::exchange(_impl->drawn, {});
}

void PhBoxToolLayerComponent::onStop() { _impl->batch.invalidate(); }

PhSceneComposite *PhBoxToolLayerComponent::sceneComposite() const {
  auto *node = layer();
  return node ? dynamic_cast<PhSceneComposite *>(node->scene()) : nullptr;
}

bool PhBoxToolLayerComponent::onEvent(const PhEvent &event) {
  if (const auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (const auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhBoxToolLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
  auto *scene = sceneComposite();
  if (e.button != PhMouseButtonEvent::Button::Left || !scene)
    return false;
  const PhVector2f at(e.x, e.y);
  _impl->mouse = Impl::Mouse{at, e.modifiers};
  if (e.action == PhMouseButtonEvent::Action::Press) {
    _impl->pressedAt = at;
    _impl->from = Impl::target(*scene, *_impl->mouse);
    _impl->dragged = false;
    _impl->held = true;
    return true;
  }
  if (!_impl->held)
    return false;
  if (PhVector2f(at - _impl->pressedAt).norm() > kDragPx)
    _impl->dragged = true;
  commit();
  _impl->held = false;
  return true;
}

bool PhBoxToolLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  if (!sceneComposite())
    return false;
  const PhVector2f at(e.x, e.y);
  _impl->mouse = Impl::Mouse{at, e.modifiers};
  if (!_impl->held)
    return false; // the view may be panned meanwhile
  if (PhVector2f(at - _impl->pressedAt).norm() > kDragPx)
    _impl->dragged = true;
  return true;
}

void PhBoxToolLayerComponent::commit() {
  if (_impl->makes == Makes::Text)
    makeText();
  else
    makeShape();
}

void PhBoxToolLayerComponent::makeShape() {
  PhSceneComposite &scene = *sceneComposite();
  auto made = phMakePresetNode<PhLayer>("ShapeLayerComponent");
  if (!made)
    return;
  const auto place = PhDrawnLayer::at(scene, _impl->from);
  if (_impl->dragged) {
    const Box world = _impl->box(scene);
    const Box box = Box::around(moved(place.toParent, world.least),
                                moved(place.toParent, world.most));
    made->setSize(
        {std::max(box.size().x(), 1.0f), std::max(box.size().y(), 1.0f)});
    made->setPosition(box.middle());
  } else {
    made->setPosition(moved(place.toParent, _impl->from));
  }
  made->getComponent<PhShapeLayerComponent>()->setKind(kindOf(_impl->makes));
  PhLayer *layer = place.add(scene, std::move(made), nameOf(_impl->makes));
  _impl->drawn = {layer->id(), true};
}

void PhBoxToolLayerComponent::makeText() {
  PhSceneComposite &scene = *sceneComposite();
  if (!_impl->dragged) {
    PhLayer *hit = scene.pickLayer(
        scene.viewportToWorld(_impl->pressedAt.x(), _impl->pressedAt.y()),
        static_cast<uint32_t>(PhNodeFlag::NotSelectable));
    if (hit && hit->getComponent<PhTextLayerComponent>()) {
      _impl->drawn = {hit->id(), false};
      return;
    }
  }
  auto made = phMakePresetNode<PhLayer>("TextLayerComponent");
  if (!made)
    return;
  const auto place = PhDrawnLayer::at(scene, _impl->from);
  if (_impl->dragged) {
    const Box world = _impl->box(scene);
    const Box box = Box::around(moved(place.toParent, world.least),
                                moved(place.toParent, world.most));
    made->getComponent<PhTextLayerComponent>()->setWrapLength(
        std::max(box.size().x(), 1.0f));
    // From the upper left corner on.
    const PhVector2f size = made->size();
    made->setPosition(
        {box.least.x() + size.x() * 0.5f, box.most.y() - size.y() * 0.5f});
  } else {
    const PhVector2f start = moved(place.toParent, _impl->from);
    made->setPosition({start.x() + made->size().x() * 0.5f, start.y()});
  }
  PhLayer *layer = place.add(scene, std::move(made), nameOf(Makes::Text));
  _impl->drawn = {layer->id(), true};
}

void PhBoxToolLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                            const PhMatrix4f &ortho) {
  auto *scene = sceneComposite();
  if (!scene || !_impl->mouse)
    return;
  const auto width = static_cast<float>(scene->viewportWidth());
  const auto height = static_cast<float>(scene->viewportHeight());
  if (width <= 0.0f || height <= 0.0f)
    return;
  PhPrimitiveBatch &batch = _impl->batch;
  batch.setDepthFormat(PhGpuTextureFormat::Unknown);
  batch.clear();
  const auto place = [](const PhVector2f &world) {
    return PhVector3f(world.x(), world.y(), 0.0f);
  };

  if (!_impl->held) {
    batch.addPoint(place(Impl::target(*scene, *_impl->mouse)), kPointPx,
                   kPointColor);
  } else if (_impl->dragged) {
    const Box box = _impl->box(*scene);
    const PhVector2f size = box.size();
    batch.addRect2d(box.least.x(), box.least.y(), size.x(), size.y(),
                    kBoxWidthPx, kBoxColor);
    if (_impl->makes != Makes::Text) {
      const PhVectorTransform there{size.x(), 0.0f,          0.0f,
                                    size.y(), box.least.x(), box.least.y()};
      const float tolerance =
          kOutlineTolerancePx / std::max(scene->viewZoom(), 1e-4f);
      std::vector<PhVector3f> way;
      for (const auto &line :
           _impl->sample.asPath().path().lines(there, tolerance)) {
        way.clear();
        for (const PhVector2f &point : line.points)
          way.push_back(place(point));
        if (way.size() >= 2)
          batch.addPolyline(way.data(), way.size(), kLineWidthPx, kLineColor,
                            line.closed);
      }
    }
  }
  batch.flush(cb, ortho, width, height);
}

PH_REGISTRATION {
  PhType<PhBoxToolLayerComponent>("BoxToolLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}

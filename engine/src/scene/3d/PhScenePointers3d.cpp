#include "scene/3d/PhScenePointers3d.hpp"

#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"
#include "scene/PhPointerBoard.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace {

struct Hit {
  PhNode3d *node = nullptr;
  PhTouch3d touch;
};

// The nearest thing along the ray, no further than the camera draws.
Hit nearestOn(const PhPictureRay3d &ray, const PhScene3d &scene) {
  Hit best;
  best.touch.t = ray.length;
  const auto isEditorOnly = [](const PhNode3d *node) {
    for (; node; node = node->parent())
      if (node->hasFlag(PhNodeFlag::EditorOnly))
        return true;
    return false;
  };
  for (PhComponent3d *component : scene.alongRay(
           ray.origin, ray.direction, ray.eye ? &*ray.eye : nullptr)) {
    PhNode3d *node = component->node();
    if ((node->shownLayers() & ray.layers) == 0 || isEditorOnly(node))
      continue;
    const PhTouch3d touch = component->touch(ray);
    if (touch.t >= 0.0f && touch.t <= best.touch.t)
      best = {node, touch};
  }
  return best;
}

std::optional<PhPictureRay3d> shownTo(const PhCameraComponent3d &camera,
                                      std::optional<PhPictureRay3d> ray) {
  if (ray) {
    ray->layers = camera.cullingMask();
    const PhMatrix4f world = camera.viewMatrix().inverse();
    ray->eye = PhVector3f(world(0, 3), world(1, 3), world(2, 3));
  }
  return ray;
}

template <typename Chain>
bool contains(const Chain &chain, const PhNode3d *node) {
  return node && std::ranges::any_of(chain, [&](const auto &each) {
           return each.get() == node;
         });
}

template <typename Chain> std::vector<std::string> idsOf(const Chain &chain) {
  std::vector<std::string> ids;
  for (const auto &each : chain)
    if (const auto *node = each.get())
      ids.push_back(node->id());
  return ids;
}

} // namespace

void PhScenePointers3d::setView(PhCameraComponent3d *camera,
                                const PhVector2f &size) {
  _viewCamera = PhRef<PhCameraComponent3d>(camera);
  _viewSize = size;
}

std::optional<PhPictureRay3d>
PhScenePointers3d::rayOf(const PhScenePointer &event) const {
  if (event.phase == PhScenePointer::Phase::Cancel)
    return std::nullopt;
  if (event.viewPixel) {
    const auto *camera = _viewCamera.get();
    if (!camera || _viewSize.x() <= 0.0f || _viewSize.y() <= 0.0f)
      return std::nullopt;
    return shownTo(*camera,
                   camera->viewToRay({event.pixel.x() / _viewSize.x(),
                                      event.pixel.y() / _viewSize.y()}));
  }
  PhObject *source = _scene.findObjectById(event.cameraId);
  if (const auto *camera = dynamic_cast<PhCameraComponent3d *>(source))
    return shownTo(*camera, camera->pictureToRay(event.uv, event.aspect));
  // What a projector is sent is drawn from where it stands (renderCameraFeeds).
  if (const auto *projector = dynamic_cast<PhProjectorComponent3d *>(source)) {
    PhNode3d rig("ProjectorEye");
    auto eye = std::make_shared<PhCameraComponent3d>();
    rig.addComponent(eye);
    projector->aimEye(rig, *eye);
    return shownTo(*eye, eye->pictureToRay(event.uv, event.aspect));
  }
  return std::nullopt;
}

void PhScenePointers3d::take(const PhScenePointer &event) {
  if (event.phase == PhScenePointer::Phase::Move) {
    _pointers[event.pointer].move = event;
    return;
  }
  // Where it went before this comes first.
  processMove(event.pointer);
  process(event);
  if (event.phase == PhScenePointer::Phase::Cancel)
    _pointers.erase(event.pointer);
}

void PhScenePointers3d::update() {
  std::vector<int> ids;
  for (const auto &[id, pointer] : _pointers)
    ids.push_back(id);
  for (const int id : ids)
    processMove(id);
}

void PhScenePointers3d::processMove(int id) {
  const auto found = _pointers.find(id);
  if (found == _pointers.end())
    return;
  if (const auto move = std::exchange(found->second.move, std::nullopt))
    process(*move);
}

void PhScenePointers3d::clear() {
  const auto pointers = std::exchange(_pointers, {});
  for (auto [id, pointer] : pointers) {
    pointer.over.clear();
    pointer.pressed.clear();
    pointer.last.pointer = id;
    report(pointer, 0.0f);
  }
}

// To every enabled component of each node, looked up again each time: a script
// answering may remove the others.
void PhScenePointers3d::tell(const Chain &nodes, const Chain &over, Hook hook,
                             const PhPointerEvent3d &event) {
  for (const auto &ref : nodes) {
    PhNode3d *node = ref.get();
    if (!node)
      continue;
    PhPointerEvent3d own = event;
    own.onSurface = contains(over, node);
    if (!own.onSurface)
      own.position = own.grabbed;
    std::vector<PhRef<PhComponent3d>> components;
    for (auto *component : node->allComponents())
      components.emplace_back(component);
    for (const auto &each : components)
      if (auto *component = each.get(); component && component->isEnabled())
        (component->*hook)(own);
  }
}

void PhScenePointers3d::report(const Pointer &pointer, float scroll) {
  if (!PhPointerBoard::isWatched())
    return;
  const PhPointerEvent3d &at = pointer.last;
  PhPointerReport report;
  report.pointer = at.pointer;
  report.over = idsOf(pointer.over);
  report.held = idsOf(pointer.pressed);
  report.position = at.position;
  report.normal = at.normal;
  report.uv = at.uv;
  report.copy = at.copy;
  report.grabbed = at.grabbed;
  report.pressedAt = at.pressedAt;
  report.scroll = scroll;
  PhPointerBoard::report(report);
}

void PhScenePointers3d::process(const PhScenePointer &event) {
  using Phase = PhScenePointer::Phase;
  // A script told of what came before may have stopped the scene.
  if (_scene.sceneState() != PhScene::SceneState::Running)
    return;
  const int id = event.pointer;
  Pointer &pointer = _pointers[id];

  PhPointerEvent3d e = pointer.last;
  e.button = event.button;
  e.pointer = id;
  e.scroll = event.scroll;

  Hit hit;
  if (const auto ray = rayOf(event)) {
    hit = nearestOn(*ray, _scene);
    e.rayOrigin = ray->origin;
    e.rayDirection = ray->direction;
    e.forward = ray->forward;
    // What is held goes along in the plane across the camera's view it was
    // pressed in.
    if (!pointer.pressed.empty()) {
      const float towards = ray->direction.dot(ray->forward);
      if (std::abs(towards) > 1e-6f)
        e.grabbed =
            ray->origin +
            ray->direction *
                ((e.pressedAt - ray->origin).dot(ray->forward) / towards);
    }
  }
  if (hit.node) {
    e.position = e.rayOrigin + e.rayDirection * hit.touch.t;
    e.normal = hit.touch.normal.dot(e.rayDirection) > 0.0f ? -hit.touch.normal
                                                           : hit.touch.normal;
    e.uv = hit.touch.uv;
    e.copy = hit.touch.copy;
  }

  Chain over;
  for (PhNode3d *node = hit.node; node; node = node->parent())
    over.emplace_back(node);

  // Pressed with a second button, it holds what it holds.
  const bool presses = event.phase == Phase::Press && pointer.pressed.empty();
  if (presses) {
    e.pressedAt = e.position;
    pointer.button = event.button;
  }
  if (pointer.pressed.empty())
    e.grabbed = e.position;

  Chain left, entered;
  for (const auto &each : pointer.over)
    if (!contains(over, each.get()))
      left.push_back(each);
  for (const auto &each : over)
    if (!contains(pointer.over, each.get()))
      entered.push_back(each);
  // Into a thing from the outside in, and out of it the other way.
  std::ranges::reverse(entered);

  const Chain held = pointer.pressed;
  if (presses)
    pointer.pressed = over;
  const bool lets =
      !held.empty() &&
      (event.phase == Phase::Cancel ||
       (event.phase == Phase::Release && event.button == pointer.button));
  if (lets)
    pointer.pressed.clear();
  pointer.over = over;
  pointer.last = e;
  report(pointer, event.phase == Phase::Scroll ? event.scroll.y() : 0.0f);
  // From here on scripts run, which may stop the scene and the pointers with
  // it: `pointer` is not read again.

  // What was hit, or is held: whichever the hook is about.
  const auto partOf = [&](const Chain &chain) {
    PhPointerEvent3d about = e;
    about.part = chain.empty() ? PhRef<PhNode3d>() : chain.front();
    return about;
  };
  if (!left.empty())
    tell(left, over, &PhComponent3d::onPointerExit, partOf(left));
  if (!entered.empty())
    tell(entered, over, &PhComponent3d::onPointerEnter, partOf(over));
  const Chain &those = held.empty() ? over : held;
  switch (event.phase) {
  case Phase::Move:
    tell(those, over, &PhComponent3d::onPointerMove, partOf(those));
    break;
  case Phase::Press:
    tell(those, over, &PhComponent3d::onPointerDown, partOf(those));
    break;
  case Phase::Release:
    // To what was pressed, wherever it is let go: a press elsewhere released
    // over a node is not its release.
    tell(held, over, &PhComponent3d::onPointerUp, partOf(held));
    break;
  case Phase::Scroll:
    tell(over, over, &PhComponent3d::onPointerScroll, partOf(over));
    break;
  case Phase::Cancel:
    tell(held, over, &PhComponent3d::onPointerUp, partOf(held));
    break;
  }
}

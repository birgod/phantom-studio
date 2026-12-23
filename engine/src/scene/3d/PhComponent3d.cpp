#include "scene/3d/PhComponent3d.hpp"

#include "core/PhObjectScript.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>

namespace {

// Nearer than this to the camera plane a point has no projection worth
// trusting; geometry is cut there before it is projected.
constexpr float kNearW = 1e-5f;

PhVector4f project(const PhMatrix4f &viewProjection, const PhVector3f &p) {
  return PhVector4f(viewProjection * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
}

PhVector2f toScreen(const PhVector4f &clip, const PhRectPickContext &context) {
  return {(clip(0) / clip(3) * 0.5f + 0.5f) * context.viewportWidth,
          (0.5f - clip(1) / clip(3) * 0.5f) * context.viewportHeight};
}

} // namespace

float PhPickContext::hitMarker(const PhVector3f &point, float radiusPx) const {
  const auto clip =
      viewProjection * PhVector4f(point.x(), point.y(), point.z(), 1.0f);
  const float w = clip(3);
  if (w <= 0.0f)
    return -1.0f;
  const PhVector2f screen((clip(0) / w * 0.5f + 0.5f) * viewportWidth,
                          (0.5f - clip(1) / w * 0.5f) * viewportHeight);
  if ((cursor - screen).norm() > radiusPx)
    return -1.0f;
  const float t = (point - rayOrigin).dot(rayDirection);
  return t > 0.0f ? t : -1.0f;
}

PhRectPickContext PhRectPickContext::withModel(const PhMatrix4f &model) const {
  PhRectPickContext local = *this;
  local.viewProjection = viewProjection * model;
  return local;
}

bool PhRectPickContext::containsPoint(const PhVector3f &point) const {
  const PhVector4f clip = project(viewProjection, point);
  if (clip(3) <= kNearW)
    return false;
  const PhVector2f screen = toScreen(clip, *this);
  return screen.x() >= min.x() && screen.x() <= max.x() &&
         screen.y() >= min.y() && screen.y() <= max.y();
}

bool PhRectPickContext::overlaps(std::span<const PhVector3f> polygon) const {
  // Cutting a convex polygon at one plane adds at most one corner.
  constexpr size_t kMaxCorners = 8;
  if (polygon.empty() || polygon.size() >= kMaxCorners)
    return false;

  // Keep the part in front of the camera: in clip space w = kNearW is a plane.
  std::array<PhVector4f, kMaxCorners> clip;
  for (size_t i = 0; i < polygon.size(); ++i)
    clip[i] = project(viewProjection, polygon[i]);
  std::array<PhVector2f, kMaxCorners> screen;
  size_t count = 0;
  for (size_t i = 0; i < polygon.size(); ++i) {
    const PhVector4f &a = clip[i];
    const PhVector4f &b = clip[(i + 1) % polygon.size()];
    const bool aIn = a(3) > kNearW;
    const bool bIn = b(3) > kNearW;
    if (aIn)
      screen[count++] = toScreen(a, *this);
    if (aIn != bIn) {
      const float t = (kNearW - a(3)) / (b(3) - a(3));
      screen[count++] = toScreen(PhVector4f(a + (b - a) * t), *this);
    }
  }
  if (count == 0)
    return false;

  // Separating axes: the rectangle's two, then each edge's normal.
  auto separated = [&](const PhVector2f &axis) {
    float lo = std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::lowest();
    for (size_t i = 0; i < count; ++i) {
      const float d = screen[i].dot(axis);
      lo = std::min(lo, d);
      hi = std::max(hi, d);
    }
    float rectLo = std::numeric_limits<float>::max();
    float rectHi = std::numeric_limits<float>::lowest();
    for (const PhVector2f corner : {min, max, PhVector2f(min.x(), max.y()),
                                    PhVector2f(max.x(), min.y())}) {
      const float d = corner.dot(axis);
      rectLo = std::min(rectLo, d);
      rectHi = std::max(rectHi, d);
    }
    return hi < rectLo || lo > rectHi;
  };
  if (separated({1.0f, 0.0f}) || separated({0.0f, 1.0f}))
    return false;
  for (size_t i = 0; i < count; ++i) {
    const PhVector2f edge = screen[(i + 1) % count] - screen[i];
    if (edge.squaredNorm() > 1e-12f && separated({-edge.y(), edge.x()}))
      return false;
  }
  return true;
}

bool PhRectPickContext::mayOverlap(const PhAABB &box) const {
  if (!box.isValid())
    return false;
  PhVector2f lo(std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max());
  PhVector2f hi(std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest());
  for (int corner = 0; corner < 8; ++corner) {
    const PhVector3f p((corner & 1) ? box.max.x() : box.min.x(),
                       (corner & 2) ? box.max.y() : box.min.y(),
                       (corner & 4) ? box.max.z() : box.min.z());
    const PhVector4f clip = project(viewProjection, p);
    // Behind or across the camera the corners do not bound the projection.
    if (clip(3) <= kNearW)
      return true;
    const PhVector2f screen = toScreen(clip, *this);
    lo = {std::min(lo.x(), screen.x()), std::min(lo.y(), screen.y())};
    hi = {std::max(hi.x(), screen.x()), std::max(hi.y(), screen.y())};
  }
  return hi.x() >= min.x() && lo.x() <= max.x() && hi.y() >= min.y() &&
         lo.y() <= max.y();
}

PhComponent3d::PhComponent3d() = default;
PhComponent3d::~PhComponent3d() = default;

PhNode3d *PhComponent3d::node() const {
  return static_cast<PhNode3d *>(ownerNode());
}

void PhComponent3d::onOwnerChanged() { notifyPropertyChanged("node"); }

double PhComponent3d::contentTime() const {
  const auto *owner = node();
  const PhScene *scene = owner ? owner->scene() : nullptr;
  return scene ? scene->contentTime() : 0.0;
}

PhTransformf &PhComponent3d::transform() {
  static thread_local PhTransformf dummy;
  auto *owner = node();
  if (!owner)
    return dummy;
  return owner->transform();
}

const PhTransformf &PhComponent3d::transform() const {
  static thread_local PhTransformf dummy;
  auto *owner = node();
  if (!owner)
    return dummy;
  return owner->transform();
}

PhNode3d *PhPointerEvent3d::hitNode() const { return part.get(); }

void PhComponent3d::onPointerDown(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerDown",
                   std::make_shared<PhPointerEvent3d>(event));
}
void PhComponent3d::onPointerUp(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerUp",
                   std::make_shared<PhPointerEvent3d>(event));
}
void PhComponent3d::onPointerEnter(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerEnter",
                   std::make_shared<PhPointerEvent3d>(event));
}
void PhComponent3d::onPointerExit(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerExit",
                   std::make_shared<PhPointerEvent3d>(event));
}
void PhComponent3d::onPointerMove(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerMove",
                   std::make_shared<PhPointerEvent3d>(event));
}
void PhComponent3d::onPointerScroll(const PhPointerEvent3d &event) {
  phCallScriptHook(this, "onPointerScroll",
                   std::make_shared<PhPointerEvent3d>(event));
}

PH_REGISTRATION {
  using E = PhPointerEvent3d;
  PhType<E>("PointerEvent3d")
      .module("Scene3d")
      .constructor<>()
      .property("position", &E::position)
      .meta(PhMeta::Description,
            "Where it is on what is under it; off that, where the point "
            "pressed has been carried to")
      .property("onSurface", &E::onSurface)
      .meta(PhMeta::Description, "Whether it is on the node told")
      .property("normal", &E::normal)
      .meta(PhMeta::Description, "The way the surface faces there")
      .property("uv", &E::uv)
      .meta(PhMeta::Description, "Where in the mesh's texture that is")
      .property("copy", &E::copy)
      .meta(PhMeta::Description,
            "Which of a Mesh Copies' copies, from 0; -1 for anything else")
      .property("grabbed", &E::grabbed)
      .meta(PhMeta::Description,
            "The point that was pressed, carried along as far from the camera "
            "as it was")
      .property("pressedAt", &E::pressedAt)
      .meta(PhMeta::Description, "Where it was pressed")
      .property("rayOrigin", &E::rayOrigin)
      .property("rayDirection", &E::rayDirection)
      .meta(PhMeta::Description, "The line from the camera through the pointer")
      .property("forward", &E::forward)
      .meta(PhMeta::Description, "The way the camera looks")
      .property("button", &E::button)
      .meta(PhMeta::Description, "0 left, 1 middle, 2 right")
      .property("pointer", &E::pointer)
      .meta(PhMeta::Description,
            "Which mouse or finger: a press and its release share one")
      .property("scroll", &E::scroll)
      .meta(PhMeta::Description,
            "How far a wheel turned, in notches (+y away from the user)")
      .readOnlyProperty("part", &E::hitNode)
      .meta(PhMeta::Description,
            "The node itself that was hit: this one or one below it");

  PhType<PhComponent3d>("Component3d")
      .module("Scene3d")
      // A scripted component is a PhComponent3d with a script in its slot --
      // there is no separate class to be. The constructor is what a script
      // class needs: creating one by name creates this and attaches the
      // script to it.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .typeMeta(PhMeta::NodePreset, "Script")
      .typeMeta(PhMeta::PresetCategory, "3D")
      .scriptable()
      .base<PhComponent>()
      .readOnlyProperty("node", &PhComponent3d::node)
      .virtualMethod("onPointerDown", &PhComponent3d::onPointerDown)
      .params({"event"})
      .virtualMethod("onPointerUp", &PhComponent3d::onPointerUp)
      .params({"event"})
      .virtualMethod("onPointerEnter", &PhComponent3d::onPointerEnter)
      .params({"event"})
      .virtualMethod("onPointerExit", &PhComponent3d::onPointerExit)
      .params({"event"})
      .virtualMethod("onPointerMove", &PhComponent3d::onPointerMove)
      .params({"event"})
      .virtualMethod("onPointerScroll", &PhComponent3d::onPointerScroll)
      .params({"event"});
}

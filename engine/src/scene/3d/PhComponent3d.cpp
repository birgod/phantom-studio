#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <array>
#include <limits>

struct PhComponent3d::Impl {
  PhNode3d *node = nullptr;
  uint32_t flags = 0;
};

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

PhComponent3d::PhComponent3d() : _impl(std::make_unique<Impl>()) {}

PhComponent3d::~PhComponent3d() {
  if (_impl->node) {
    _impl->node->removeComponent(this);
  }
}

PhNode3d *PhComponent3d::getNode() const { return _impl->node; }

void PhComponent3d::setNode(PhNode3d *node) {
  if (_impl->node == node) {
    return;
  }
  _impl->node = node;
  // Its node's scene's, as the node is; kept when it leaves.
  if (PhScene *scene = node ? node->getScene() : nullptr)
    setAffinity(scene);
  notifyPropertyChanged("node");
}

bool PhComponent3d::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  return _impl->node && _impl->node->isLockedInHierarchy();
}

void PhComponent3d::setFlag(PhComponentFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhComponent3d::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

PhTransformf &PhComponent3d::transform() {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

const PhTransformf &PhComponent3d::transform() const {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

PH_REGISTRATION {
  PhType<PhComponent3d>("Component3d")
      .module("Scene3d")
      // A scripted component is a PhComponent3d with a script in its slot --
      // there is no separate class to be. The constructor is what a script
      // class needs: creating one by name creates this and attaches the
      // script to it.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "3D")
      .scriptable()
      .base_class<PhSceneObject>()
      .readonly_property("node", &PhComponent3d::getNode)
      .method("getNode", &PhComponent3d::getNode);
}

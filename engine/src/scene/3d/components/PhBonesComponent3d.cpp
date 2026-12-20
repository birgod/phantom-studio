#include "scene/3d/components/PhBonesComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

namespace {

constexpr float kLinePx = 1.5f;
constexpr float kJointPx = 3.5f;
constexpr float kPickPx = 6.0f;

PhVector3f originOf(const PhNode3d &node) {
  const PhMatrix4f m = node.worldMatrix();
  return PhVector3f(m(0, 3), m(1, 3), m(2, 3));
}

PhVector3f sideOf(const PhNode3d &node) {
  const PhMatrix4f m = node.worldMatrix();
  return PhVector3f(m(0, 0), m(1, 0), m(2, 0));
}

// The bones under `root`, as segments from a joint to each joint under it, and
// the joints. A leaf holding a mesh is not a bone. `sides` (if given) holds,
// per segment, the head joint's x axis: which way the bone is rolled.
void bonesOf(const PhNode3d &root, std::vector<PhVector3f> &segments,
             std::vector<PhVector3f> &joints,
             std::vector<PhVector3f> *sides = nullptr) {
  const std::function<bool(const PhNode3d &, const PhNode3d *)> walk =
      [&](const PhNode3d &node, const PhNode3d *parent) {
        const size_t mark = segments.size();
        const size_t jointMark = joints.size();
        bool kept = false;
        for (const auto *child : node.children())
          kept = walk(*child, &node) || kept;
        if (!kept && node.getComponent<PhMeshComponent3d>()) {
          segments.resize(mark);
          joints.resize(jointMark);
          if (sides)
            sides->resize(mark / 2);
          return false;
        }
        joints.push_back(originOf(node));
        if (parent && parent != &root) {
          segments.push_back(originOf(*parent));
          segments.push_back(originOf(node));
          if (sides)
            sides->push_back(sideOf(*parent));
        }
        return true;
      };
  for (const auto *child : root.children())
    walk(*child, &root);
}

// A bone as Blender draws it: an octahedron from head to tail, widest a tenth
// of the way down, a tenth of its length across. Its square waist is turned
// with the head joint, so it shows the bone's roll as well as which end is the
// parent.
void addBone(PhPrimitiveBatch &batch, const PhVector3f &head,
             const PhVector3f &tail, PhVector3f side, const PhColor &color) {
  const PhVector3f along = tail - head;
  const float length = along.norm();
  if (length <= 1e-6f)
    return;
  const PhVector3f dir = along / length;
  side -= dir * side.dot(dir);
  if (side.squaredNorm() < 1e-8f) {
    // The joint's x axis runs down the bone: any square waist will do.
    side = dir.cross(std::abs(dir.y()) < 0.9f ? PhVector3f::UnitY()
                                              : PhVector3f::UnitX());
  }
  side = side.normalized() * (length * 0.1f);
  const PhVector3f up = dir.cross(side);
  const PhVector3f waist = head + along * 0.1f;
  const PhVector3f corners[4] = {waist + side, waist + up, waist - side,
                                 waist - up};
  for (int i = 0; i < 4; ++i) {
    batch.addLine(head, corners[i], kLinePx, color);
    batch.addLine(corners[i], tail, kLinePx, color);
    batch.addLine(corners[i], corners[(i + 1) % 4], kLinePx, color);
  }
}

bool toScreen(const PhPickContext &context, const PhVector3f &p,
              PhVector2f &out) {
  const auto clip =
      context.viewProjection * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
  if (clip(3) <= 1e-6f)
    return false;
  out = PhVector2f((clip(0) / clip(3) * 0.5f + 0.5f) * context.viewportWidth,
                   (0.5f - clip(1) / clip(3) * 0.5f) * context.viewportHeight);
  return true;
}

} // namespace

void PhBonesComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  const PhNode3d *root = node();
  if (!root)
    return;
  std::vector<PhVector3f> segments, joints, sides;
  bonesOf(*root, segments, joints, &sides);
  const PhColor color = context.selected ? PhColor(1.0f, 0.6f, 0.1f, 1.0f)
                                         : PhColor(0.85f, 0.88f, 0.95f, 1.0f);
  for (size_t i = 0; i + 1 < segments.size(); i += 2)
    addBone(context.batch, segments[i], segments[i + 1], sides[i / 2], color);
  for (const auto &joint : joints)
    context.batch.addSphere(joint, context.worldPerPixel(joint) * kJointPx,
                            color);
}

float PhBonesComponent3d::pick(const PhPickContext &context) const {
  const PhNode3d *root = node();
  if (!root)
    return -1.0f;
  std::vector<PhVector3f> segments, joints;
  bonesOf(*root, segments, joints);
  float nearest = std::numeric_limits<float>::max();
  const auto hit = [&](const PhVector3f &at) {
    const float t = (at - context.rayOrigin).dot(context.rayDirection);
    if (t > 0.0f)
      nearest = std::min(nearest, t);
  };
  for (const auto &joint : joints) {
    PhVector2f s;
    if (toScreen(context, joint, s) && (context.cursor - s).norm() <= kPickPx)
      hit(joint);
  }
  for (size_t i = 0; i + 1 < segments.size(); i += 2) {
    PhVector2f a, b;
    if (!toScreen(context, segments[i], a) ||
        !toScreen(context, segments[i + 1], b))
      continue;
    const PhVector2f ab = b - a;
    const float length = ab.squaredNorm();
    const float t =
        length > 0.0f
            ? std::clamp((context.cursor - a).dot(ab) / length, 0.0f, 1.0f)
            : 0.0f;
    if ((context.cursor - (a + ab * t)).norm() <= kPickPx)
      hit(segments[i] + (segments[i + 1] - segments[i]) * t);
  }
  return nearest == std::numeric_limits<float>::max() ? -1.0f : nearest;
}

bool PhBonesComponent3d::pickRect(const PhRectPickContext &context) const {
  const PhNode3d *root = node();
  if (!root)
    return false;
  std::vector<PhVector3f> segments, joints;
  bonesOf(*root, segments, joints);
  for (size_t i = 0; i + 1 < segments.size(); i += 2)
    if (context.overlaps(std::span<const PhVector3f>(&segments[i], 2)))
      return true;
  for (const auto &joint : joints)
    if (context.containsPoint(joint))
      return true;
  return false;
}

PH_REGISTRATION {
  PhType<PhBonesComponent3d>("BonesComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::Unique)
      .type_meta(PhMeta::Description,
                 "Shows the skeleton under this node in the editor, and makes "
                 "it something to click.");
}

#include "scene/3d/components/PhVisibleRangeComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>

namespace {

PhVector3f originOf(const PhNode3d &node) {
  const PhMatrix4f world = node.worldMatrix();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

float atLeastNone(float metres) {
  return std::isfinite(metres) ? std::max(metres, 0.0f) : 0.0f;
}

} // namespace

struct PhVisibleRangeComponent3d::Impl {
  // Read while a picture is drawn.
  std::atomic<float> from{0.0f};
  std::atomic<float> to{0.0f};
};

PhVisibleRangeComponent3d::PhVisibleRangeComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhVisibleRangeComponent3d::~PhVisibleRangeComponent3d() = default;

float PhVisibleRangeComponent3d::from() const { return _impl->from; }
void PhVisibleRangeComponent3d::setFrom(float metres) {
  _impl->from = atLeastNone(metres);
  notifyPropertyChanged("from");
  notifyPropertyChanged("status");
}
float PhVisibleRangeComponent3d::to() const { return _impl->to; }
void PhVisibleRangeComponent3d::setTo(float metres) {
  _impl->to = atLeastNone(metres);
  notifyPropertyChanged("to");
  notifyPropertyChanged("status");
}

bool PhVisibleRangeComponent3d::shows(float distance) const {
  const float to = _impl->to;
  // One that is no number shows it.
  return !(distance < _impl->from) && !(to > 0.0f && distance >= to);
}

bool PhVisibleRangeComponent3d::shows(const PhNode3d &node,
                                      const PhVector3f &eye) {
  const auto *range = node.getComponent<PhVisibleRangeComponent3d>();
  return !range || !range->isEnabled() ||
         range->shows((originOf(node) - eye).norm());
}

PhDiagnostic PhVisibleRangeComponent3d::status() const {
  const float from = _impl->from, to = _impl->to;
  if (to > 0.0f && to <= from)
    return PhDiagnostic::warning(
        "Seen from nowhere: To is to be further than From.");
  if (from <= 0.0f && to <= 0.0f)
    return PhDiagnostic::info("Seen from everywhere: set From or To.");
  return PhDiagnostic::ok(to > 0.0f
                              ? std::format("Seen from {} to {} m.", from, to)
                              : std::format("Seen from {} m on.", from));
}

void PhVisibleRangeComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!context.selected || !node())
    return;
  const PhVector3f center = originOf(*node());
  for (const float radius : {from(), to()})
    if (radius > 0.0f)
      context.batch.addWireSphere(center, radius, 1.5f,
                                  PhColor(0.35f, 0.75f, 1.0f, 0.8f), 96);
}

PH_REGISTRATION {
  PhType<PhVisibleRangeComponent3d>("VisibleRangeComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .property("from", &PhVisibleRangeComponent3d::from,
                &PhVisibleRangeComponent3d::setFrom)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far from a camera this node, and all under it, begins to be "
            "seen, in metres. 0: from right in front of it.")
      .property("to", &PhVisibleRangeComponent3d::to,
                &PhVisibleRangeComponent3d::setTo)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "From how far on it is no longer seen, in metres; 0: it always "
            "is. Something else at the same place whose From is this takes "
            "over without a gap.")
      .readOnlyProperty("status", &PhVisibleRangeComponent3d::status)
      .meta(PhMeta::Transient);
}

#include "scene/3d/components/PhNearbyComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace {

PhVector3f originOf(const PhNode3d &node) {
  const PhMatrix4f world = node.worldMatrix();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

} // namespace

struct PhNearbyComponent3d::Impl {
  float radius = 1.0f;
  std::string tag;

  int count = 0;
  std::string nearest;
  float nearestDistance = 1.0f;
  int entered = 0;
  std::string lastEntered;
  int left = 0;
  std::string lastLeft;
  // Those there by PhObject::serial, with their names: one may be gone.
  std::map<uint64_t, std::string> there;
};

PhNearbyComponent3d::PhNearbyComponent3d() : _impl(std::make_unique<Impl>()) {}

PhNearbyComponent3d::~PhNearbyComponent3d() = default;

float PhNearbyComponent3d::radius() const { return _impl->radius; }
void PhNearbyComponent3d::setRadius(float metres) {
  _impl->radius = std::isfinite(metres) ? std::max(metres, 0.0f) : 0.0f;
  notifyPropertyChanged("radius");
}
const std::string &PhNearbyComponent3d::tag() const { return _impl->tag; }
void PhNearbyComponent3d::setTag(const std::string &tag) {
  _impl->tag = tag;
  notifyPropertyChanged("tag");
}

int PhNearbyComponent3d::count() const { return _impl->count; }
const std::string &PhNearbyComponent3d::nearest() const {
  return _impl->nearest;
}
float PhNearbyComponent3d::nearestDistance() const {
  return _impl->nearestDistance;
}
int PhNearbyComponent3d::entered() const { return _impl->entered; }
const std::string &PhNearbyComponent3d::lastEntered() const {
  return _impl->lastEntered;
}
int PhNearbyComponent3d::left() const { return _impl->left; }
const std::string &PhNearbyComponent3d::lastLeft() const {
  return _impl->lastLeft;
}

std::vector<PhNode3d *> PhNearbyComponent3d::nodes() const {
  const auto *on = node();
  const auto *scene =
      on ? dynamic_cast<const PhScene3d *>(on->scene()) : nullptr;
  return scene ? scene->nodesNear(originOf(*on), _impl->radius, _impl->tag, on)
               : std::vector<PhNode3d *>();
}

void PhNearbyComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->entered = _impl->left = 0;
  _impl->lastEntered.clear();
  _impl->lastLeft.clear();
  _impl->there.clear();
}

void PhNearbyComponent3d::lateUpdateContent() {
  const auto *on = node();
  const auto *scene =
      on ? dynamic_cast<const PhScene3d *>(on->scene()) : nullptr;
  if (!scene)
    return;
  const auto found =
      scene->nearby(originOf(*on), _impl->radius, _impl->tag, on);
  const auto tell = [this](auto &value, auto now, const char *name) {
    if (value == now)
      return;
    value = std::move(now);
    notifyPropertyChanged(name);
  };

  std::map<uint64_t, std::string> there;
  std::string came, went;
  int entered = _impl->entered, left = _impl->left;
  for (const PhScene3d::Nearby &each : found) {
    const uint64_t serial = each.node->serial();
    there.emplace(serial, each.node->name());
    if (!_impl->there.contains(serial)) {
      ++entered;
      came = each.node->name();
    }
  }
  for (const auto &[serial, name] : _impl->there)
    if (!there.contains(serial)) {
      ++left;
      went = name;
    }
  _impl->there = std::move(there);

  tell(_impl->count, static_cast<int>(found.size()), "count");
  tell(_impl->nearest, found.empty() ? std::string() : found[0].node->name(),
       "nearest");
  tell(_impl->nearestDistance,
       found.empty() ? _impl->radius : found[0].distance, "nearestDistance");
  // The names first: whoever hears of the numbers reads them.
  if (entered != _impl->entered)
    tell(_impl->lastEntered, came, "lastEntered");
  if (left != _impl->left)
    tell(_impl->lastLeft, went, "lastLeft");
  tell(_impl->entered, entered, "entered");
  tell(_impl->left, left, "left");
}

void PhNearbyComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!context.selected || !node() || _impl->radius <= 0.0f)
    return;
  const PhColor color = _impl->count > 0 ? PhColor(0.35f, 0.9f, 0.45f, 0.8f)
                                         : PhColor(0.35f, 0.75f, 1.0f, 0.8f);
  context.batch.addWireSphere(originOf(*node()), _impl->radius, 1.5f, color,
                              96);
}

PH_REGISTRATION {
  PhType<PhNearbyComponent3d>("NearbyComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Sensor")
      .typeMeta(PhMeta::Description,
                "Finds the things near its node: how many there are, which is "
                "the nearest, and when one comes or goes.")
      .property("radius", &PhNearbyComponent3d::radius,
                &PhNearbyComponent3d::setRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far it looks from the node's origin, in metres. Something is "
            "within it once the box round it is.")
      .property("tag", &PhNearbyComponent3d::tag, &PhNearbyComponent3d::setTag)
      .meta(PhMeta::Widget, "tag")
      .meta(PhMeta::Description,
            "Only what has this tag, each with all that is under it. Empty: "
            "every node.")
      .readOnlyProperty("count", &PhNearbyComponent3d::count)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many things are there now.")
      .readOnlyProperty("nearest", &PhNearbyComponent3d::nearest)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The name of the nearest; empty when there is none.")
      .readOnlyProperty("nearestDistance",
                        &PhNearbyComponent3d::nearestDistance)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far off the nearest is, to the box round it: 0 within it, "
            "and the radius when there is none.")
      .readOnlyProperty("entered", &PhNearbyComponent3d::entered)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "One more for each that came since the scene started, those there "
            "from the first included. Last Entered says which it was.")
      .readOnlyProperty("lastEntered", &PhNearbyComponent3d::lastEntered)
      .meta(PhMeta::Transient)
      .readOnlyProperty("left", &PhNearbyComponent3d::left)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "One more for each that went since the scene started. Last Left "
            "says which it was.")
      .readOnlyProperty("lastLeft", &PhNearbyComponent3d::lastLeft)
      .meta(PhMeta::Transient)
      .method("nodes", &PhNearbyComponent3d::nodes)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "Those that are there now, nearest first.");
}
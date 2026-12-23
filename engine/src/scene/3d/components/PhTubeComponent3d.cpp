#include "scene/3d/components/PhTubeComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <format>
#include <utility>

void PhTubeComponent3d::setSpline(PhRef<PhNode3d> spline) {
  if (_spline.get() == spline.get())
    return;
  // Looked at in the next step, which finds another path.
  _spline = std::move(spline);
  notifyPropertyChanged("spline");
}
void PhTubeComponent3d::setRadius(float metres) {
  change(_tube.radius, std::max(metres, 0.0f), "radius");
}
void PhTubeComponent3d::setSides(int sides) {
  change(_tube.sides, std::clamp(sides, 3, 256), "sides");
}
void PhTubeComponent3d::setStep(float metres) {
  change(_tube.step, std::max(metres, 0.001f), "step");
}
void PhTubeComponent3d::setFrom(float share) {
  change(_tube.from, std::clamp(share, 0.0f, 1.0f), "from");
}
void PhTubeComponent3d::setTo(float share) {
  change(_tube.to, std::clamp(share, 0.0f, 1.0f), "to");
}

bool PhTubeComponent3d::lookAround() {
  const PhNode3d *owner = node();
  const PhNode3d *on = _spline.get() ? _spline.get() : owner;
  const PhSplineComponent3d *spline = PhSplineComponent3d::on(on);
  PhSplineShape3d shape;
  if (spline)
    // Its own stays as it is wherever the node goes.
    shape = spline->shape(on == owner ? PhMatrix4f::Identity()
                                      : owner->worldMatrix().inverse() *
                                            on->worldMatrix());
  const bool had = std::exchange(_found, spline != nullptr);
  return PhSplineComponent3d::update(_path, std::move(shape)) || had != _found;
}

PhMeshModifierComponent3d::Mesh PhTubeComponent3d::modify(const Mesh &) {
  if (!_found) {
    report(PhDiagnostic::info(
        _spline.get()
            ? "That node has no Spline."
            : "Choose the node with the spline, or add a Spline beside this."));
    return nullptr;
  }
  if (!_path->isValid()) {
    report(PhDiagnostic::info(
        "The spline has fewer than two points in different places."));
    return nullptr;
  }
  float used = _tube.step;
  const Mesh made = phTubeMesh(*_path, _tube, &used);
  if (!made->isValid())
    report(PhDiagnostic::info("None of it is drawn: From is To, or the radius "
                              "is 0."));
  else if (used > _tube.step * 1.001f)
    report(PhDiagnostic::warning(std::format(
        "Drawn with a ring every {:.3f} m: more would be over two million "
        "triangles.",
        used)));
  else
    report(
        PhDiagnostic::ok(std::format("{} triangles.", made->indexCount() / 3)));
  return made;
}

PH_REGISTRATION {
  using C = PhTubeComponent3d;
  PhType<C>("TubeComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Tube")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::PresetCompanions, "SplineComponent3d")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Tube")
      .typeMeta(PhMeta::Description,
                "A tube round a Spline, as thick at each of its points as the "
                "point's scale makes it.")
      .property("spline", &C::spline, &C::setSpline)
      .meta(PhMeta::Description,
            "The node with the Spline to go round. Empty: this node's own.")
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How thick it is where a point's scale is 1.")
      .property("sides", &C::sides, &C::setSides)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description, "How round it is.")
      .property("step", &C::step, &C::setStep)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How finely it bends: from each ring of it to the next.")
      .property("from", &C::from, &C::setFrom)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Where along the spline it begins, from 0 to 1.")
      .property("to", &C::to, &C::setTo)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Where it ends. Move it from 0 to 1 and the tube grows.")
      .property("capped", &C::isCapped, &C::setCapped)
      .meta(PhMeta::Description, "Its ends are shut.");
}

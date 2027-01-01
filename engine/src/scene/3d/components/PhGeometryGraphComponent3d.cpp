#include "scene/3d/components/PhGeometryGraphComponent3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryRebuild.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhShowClock.hpp"
#include "graph/PhGeometryMaker.hpp"
#include "graph/nodes/geometry/PhGeometryNode.hpp"
#include "math/PhSplinePath3d.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhSolidFieldBaker.hpp"
#include "render/PhSolidSurface3d.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <chrono>
#include <format>
#include <map>
#include <utility>
#include <vector>

namespace {

using Values = std::map<std::string, PhVariant>;

// The first shape is waited for this long, so that a small one is there from
// the first frame on, and for whatever asks for it as the scene starts.
constexpr std::chrono::milliseconds kFirstWait{50};
// And by what would fall through the ground.
constexpr std::chrono::milliseconds kLongestWait{20000};
// The value of a face that says which of them it is of.
const std::string kPiece = "piece";

} // namespace

struct PhGeometryGraphComponent3d::Impl {
  PhRef<PhGeometryGraphResource> graph;
  PhVariant values = PhVariant(std::make_shared<Values>());
  bool isOther = true; // than what was asked for last

  PhGeometryRun run;
  // What was asked for last.
  PhGeometryMaker::Model asked;
  Mesh askedMesh;
  std::shared_ptr<const PhSplineShape3d> spline; // of its node, as it was
  double askedTime = 0.0;
  // What came of it.
  Mesh made;
  PhGeometry::Ref geometry;            // that is of
  std::shared_ptr<const Pieces> apart; // once asked for
  bool wasMade = false;
  bool usesTime = false;
  bool readsMesh = false;
  bool readsSpline = false;
  std::vector<std::pair<PhRef<PhResource>, uint64_t>> resources; // it read

  void forget() {
    made.reset();
    geometry.reset();
    apart.reset();
    wasMade = false;
  }

  // The graph's solid, where something is made of it.
  struct Solid {
    PhSolidSurface3d surface;
    PhSolidFieldBaker baker;
    std::shared_ptr<const PhShaderGraphProgram>
        program; // it was last seen with
  };
  std::unique_ptr<Solid> solid;
  std::shared_ptr<const PhGeometrySolidBox> box; // to measure it in
  std::shared_ptr<const PhDistanceField> field;  // as it was measured

  // There may be another one than was measured last.
  bool isSolidLive() const {
    if (!box || !solid)
      return false;
    const auto given = solid->surface.inputs.given();
    return solid->baker.isBusy() || given->isLive() ||
           given->program() != solid->program;
  }
  // Something of it is still to come.
  bool isSolidPending() const {
    return box && graph &&
           (!solid || solid->baker.isBusy() ||
            solid->surface.inputs.given()->program() != solid->program ||
            !graph->waitBuilt(std::chrono::milliseconds(0)));
  }
  // Whether it is another than before.
  bool measure(double time) {
    if (!box || !graph)
      return false;
    if (!solid)
      solid = std::make_unique<Solid>();
    solid->surface.inputs.setGraph(graph.shared());
    solid->surface.inputs.setValues(values);
    solid->surface.place.size = box->size;
    const auto given = solid->surface.inputs.given();
    given->updateTextures();
    solid->program = given->program();
    auto now =
        solid->baker.of(solid->surface, {1.0f, 1.0f, 1.0f}, time, box->cells);
    if (now == field)
      return false;
    field = std::move(now);
    return true;
  }
  // What a last result asked to have measured. Whether that is another.
  bool want(const std::shared_ptr<const PhGeometrySolidBox> &other) {
    if (box && other ? *box == *other : box == other)
      return false;
    box = other;
    if (!box) {
      solid.reset();
      field.reset();
    }
    return true;
  }
  std::map<std::string, PhGeometryMaker::Report> nodes;
  std::string shown;

  std::string look;
  bool looks = false;

  PhGeometryMaker::Model model() const {
    return graph ? graph->whole() : nullptr;
  }
};

PhGeometryGraphComponent3d::PhGeometryGraphComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhGeometryGraphComponent3d::~PhGeometryGraphComponent3d() = default;

PhRef<PhGeometryGraphResource> PhGeometryGraphComponent3d::graph() const {
  return _impl->graph;
}

void PhGeometryGraphComponent3d::setGraph(
    PhRef<PhGeometryGraphResource> graph) {
  if (_impl->graph.get() == graph.get())
    return;
  _impl->graph = std::move(graph);
  _impl->forget();
  _impl->want(nullptr);
  _impl->isOther = true;
  startAgain();
  notifyPropertyChanged("graph");
  notifyPropertyChanged("parameters");
}

const PhVariant &PhGeometryGraphComponent3d::values() const {
  return _impl->values;
}

void PhGeometryGraphComponent3d::setValues(const PhVariant &values) {
  const auto given = values.getAs<Values>();
  _impl->values =
      PhVariant(std::make_shared<Values>(given ? *given : Values{}));
  _impl->isOther = true;
  startAgain();
  notifyPropertyChanged("values");
}

void PhGeometryGraphComponent3d::setValue(const std::string &name,
                                          const PhVariant &value) {
  const auto held = _impl->values.getAs<Values>();
  Values all = held ? *held : Values{};
  if (value.isValid())
    all[name] = value;
  else
    all.erase(name);
  setValues(PhVariant(std::make_shared<Values>(std::move(all))));
}

PhVariant PhGeometryGraphComponent3d::parameters() const {
  return _impl->graph ? _impl->graph->declared()
                      : PhVariant(std::make_shared<std::vector<PhVariant>>());
}

void PhGeometryGraphComponent3d::look(const std::string &node) {
  if (_impl->looks && _impl->look == node)
    return;
  _impl->looks = true;
  _impl->look = node;
  _impl->isOther = true;
}

const std::map<std::string, PhGeometryMaker::Report> &
PhGeometryGraphComponent3d::nodes() const {
  return _impl->nodes;
}

const std::string &PhGeometryGraphComponent3d::shownNode() const {
  return _impl->shown;
}

bool PhGeometryGraphComponent3d::isWorking() const {
  return _impl->isOther || _impl->run.isPending() ||
         _impl->asked != _impl->model() || _impl->isSolidPending();
}

bool PhGeometryGraphComponent3d::hasLiveContent() const {
  return _impl->graph &&
         (_impl->usesTime || isWorking() || _impl->isSolidLive());
}

bool PhGeometryGraphComponent3d::takesMesh() const {
  // Until it is known, as if it did.
  return _impl->readsMesh || !_impl->wasMade;
}

bool PhGeometryGraphComponent3d::takesApart() const {
  return _impl->geometry &&
         _impl->geometry->column(PhGeometryPart::Faces, kPiece);
}

std::shared_ptr<const PhMeshModifierComponent3d::Pieces>
PhGeometryGraphComponent3d::pieces() {
  if (_impl->apart || !takesApart())
    return _impl->apart;
  std::vector<Mesh> meshes;
  for (const auto &piece : PhGeometryRebuild::split(_impl->geometry, kPiece))
    if (auto mesh = PhGeometryModify::toMesh(piece); mesh && mesh->isValid())
      meshes.push_back(std::move(mesh));
  _impl->apart = apart(meshes);
  return _impl->apart;
}

bool PhGeometryGraphComponent3d::lookAround() {
  Impl &impl = *_impl;
  if (impl.asked != impl.model()) {
    impl.isOther = true;
    notifyPropertyChanged("parameters");
  }
  if (impl.usesTime && contentTime() != impl.askedTime)
    impl.isOther = true;
  for (const auto &[resource, version] : impl.resources)
    if (resource && resource->version() != version)
      impl.isOther = true;
  if (impl.measure(contentTime()))
    impl.isOther = true;
  // Until it is known, as if it read it.
  if (impl.readsSpline || !impl.wasMade) {
    const auto *spline = PhSplineComponent3d::on(node());
    std::shared_ptr<const PhSplineShape3d> shape;
    if (spline)
      shape = std::make_shared<PhSplineShape3d>(
          spline->shape(PhMatrix4f::Identity()));
    if (shape ? !impl.spline || !(*shape == *impl.spline)
              : impl.spline != nullptr) {
      impl.spline = std::move(shape);
      impl.isOther = true;
    }
  }
  return impl.isOther || impl.run.isPending();
}

bool PhGeometryGraphComponent3d::waitForFirst() {
  if (_impl->wasMade || !_impl->run.isBusy())
    return false;
  _impl->run.wait(kLongestWait);
  return true;
}

PhMeshModifierComponent3d::Mesh
PhGeometryGraphComponent3d::modify(const Mesh &mesh) {
  Impl &impl = *_impl;
  const auto model = impl.model();
  if (!model) {
    impl.isOther = false;
    impl.asked = nullptr;
    report(PhDiagnostic::info(impl.graph ? "The graph is not there yet."
                                         : "Choose the geometry graph."));
    return mesh;
  }
  const bool isDriven = PhShowClock::isDriven();
  // Twice in a movie, where the first says that a solid has to be measured.
  for (int i = 0; i < 2; ++i) {
    if (impl.isOther || (takesMesh() && mesh != impl.askedMesh)) {
      impl.isOther = false;
      impl.asked = model;
      impl.askedMesh = mesh;
      impl.askedTime = contentTime();
      const auto values = impl.values.getAs<Values>();
      impl.run.ask({.model = model,
                    .values = values ? *values : Values{},
                    .mesh = mesh,
                    .spline = impl.spline,
                    .solid = impl.field,
                    .time = impl.askedTime,
                    .show = impl.look,
                    .showsPoints = impl.looks,
                    .isStopped = {}});
      if (isDriven)
        PhShowClock::waitUntil(
            std::format("The geometry of {}", node() ? node()->name() : name()),
            [&] { return !impl.run.isBusy(); });
      else if (!impl.wasMade)
        impl.run.wait(kFirstWait);
    }
    auto result = impl.run.take();
    if (!result || result->isStopped)
      break;
    impl.usesTime = result->usesTime;
    impl.readsMesh = result->readsMesh;
    impl.readsSpline = result->readsSpline;
    impl.resources = std::move(result->resources);
    impl.wasMade = true;
    impl.nodes = std::move(result->nodes);
    impl.shown = std::move(result->shown);
    // One that could not be made leaves the one there was; nor is there
    // anything yet of a solid that is still to be measured.
    if (result->mesh && !(result->solid && !impl.field && impl.made)) {
      impl.made = result->mesh;
      if (impl.geometry != result->geometry)
        impl.apart.reset();
      impl.geometry = result->geometry;
    }
    report(std::move(result->status));
    if (impl.want(result->solid)) {
      if (isDriven)
        PhShowClock::waitUntil(
            std::format("The solid of {}", node() ? node()->name() : name()),
            [&] {
              return impl.graph->waitBuilt(std::chrono::milliseconds(0));
            });
      // Otherwise the next step measures it (lookAround).
      impl.isOther = !isDriven || impl.measure(contentTime());
    }
    if (result->solid && !impl.field && !impl.isSolidPending() &&
        !impl.isOther) {
      const PhDiagnostic why = impl.graph->status();
      report(why.severity >= PhSeverity::Warning
                 ? why
                 : PhDiagnostic::error("The solid cannot be measured: that "
                                       "needs a graphics card."));
    }
    if (!isDriven || !impl.isOther)
      break;
  }
  return impl.made ? impl.made : mesh;
}

void PhGeometryGraphComponent3d::onUnload() {
  _impl->forget();
  _impl->askedMesh.reset();
  _impl->asked.reset();
  _impl->want(nullptr);
  _impl->isOther = true;
  PhMeshModifierComponent3d::onUnload();
}

PH_REGISTRATION {
  using Component = PhGeometryGraphComponent3d;
  PhType<Component>("GeometryGraphComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Geometry Graph")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Geometry Graph")
      .typeMeta(PhMeta::Description,
                "The shape a geometry graph makes, as the mesh of its node; "
                "with a Mesh Input in the graph, made of the mesh there is.")
      .property("graph", &Component::graph, &Component::setGraph)
      .meta(PhMeta::Description,
            "The geometry graph whose Geometry Output it shows.")
      .property("values", &Component::values, &Component::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph's Graph Input declares: a "
            "number, or a list of them for a vector or a colour. One left out "
            "is as the graph has it.")
      .method("setValue", &Component::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "One of the values; without one it is the graph's own again.")
      .readOnlyProperty("parameters", &Component::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .readOnlyProperty("isWorking", &Component::isWorking)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether what is drawn is not yet of the graph and the values "
            "there are.");
}

#include "scene/3d/components/PhGeometryGraphComponent3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhShowClock.hpp"
#include "graph/PhGeometryMaker.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "scene/3d/PhNode3d.hpp"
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

} // namespace

struct PhGeometryGraphComponent3d::Impl {
  PhRef<PhGeometryGraphResource> graph;
  PhVariant values = PhVariant(std::make_shared<Values>());
  bool isOther = true; // than what was asked for last

  PhGeometryRun run;
  // What was asked for last.
  PhGeometryMaker::Model asked;
  Mesh askedMesh;
  double askedTime = 0.0;
  // What came of it.
  Mesh made;
  bool wasMade = false;
  bool usesTime = false;
  bool readsMesh = false;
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
  _impl->made.reset();
  _impl->wasMade = false;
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
         _impl->asked != _impl->model();
}

bool PhGeometryGraphComponent3d::hasLiveContent() const {
  return _impl->graph && (_impl->usesTime || isWorking());
}

bool PhGeometryGraphComponent3d::takesMesh() const {
  // Until it is known, as if it did.
  return _impl->readsMesh || !_impl->wasMade;
}

bool PhGeometryGraphComponent3d::lookAround() {
  Impl &impl = *_impl;
  if (impl.asked != impl.model()) {
    impl.isOther = true;
    notifyPropertyChanged("parameters");
  }
  if (impl.usesTime && contentTime() != impl.askedTime)
    impl.isOther = true;
  return impl.isOther || impl.run.isPending();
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
  if (impl.isOther || (takesMesh() && mesh != impl.askedMesh)) {
    impl.isOther = false;
    impl.asked = model;
    impl.askedMesh = mesh;
    impl.askedTime = contentTime();
    const auto values = impl.values.getAs<Values>();
    impl.run.ask({.model = model,
                  .values = values ? *values : Values{},
                  .mesh = mesh,
                  .time = impl.askedTime,
                  .show = impl.look,
                  .showsPoints = impl.looks,
                  .isStopped = {}});
    if (PhShowClock::isDriven())
      PhShowClock::waitUntil(
          std::format("The geometry of {}", node() ? node()->name() : name()),
          [&] { return !impl.run.isBusy(); });
    else if (!impl.wasMade)
      impl.run.wait(kFirstWait);
  }
  if (auto result = impl.run.take(); result && !result->isStopped) {
    impl.usesTime = result->usesTime;
    impl.readsMesh = result->readsMesh;
    impl.wasMade = true;
    impl.nodes = std::move(result->nodes);
    impl.shown = std::move(result->shown);
    // One that could not be made leaves the one there was.
    if (result->mesh)
      impl.made = result->mesh;
    report(std::move(result->status));
  }
  return impl.made ? impl.made : mesh;
}

void PhGeometryGraphComponent3d::onUnload() {
  _impl->made.reset();
  _impl->askedMesh.reset();
  _impl->asked.reset();
  _impl->wasMade = false;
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

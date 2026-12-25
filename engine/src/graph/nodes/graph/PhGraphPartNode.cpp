#include "graph/nodes/graph/PhGraphPartNode.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "graph/run/PhGraphSession.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {

constexpr const char *kDefaultName = "Graph";

PhGraphLibrary *library() {
  auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
  return runs ? &runs->library() : nullptr;
}

std::string listed(const std::vector<std::string> &names) {
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text;
}

bool declareTheSame(const std::vector<PhGraphParameter> &a,
                    const std::vector<PhGraphParameter> &b) {
  return std::ranges::equal(a, b, [](const auto &x, const auto &y) {
    return x.name == y.name && x.type == y.type;
  });
}

} // namespace

struct PhGraphPartNode::Impl {
  std::string asset;
  std::shared_ptr<const PhGraphDefinition> definition;
  uint64_t stamp = 0;
  bool built = false;
  // What keeps it from being what its graph is.
  std::string error;
  // Pins the graph no longer has, kept for their wires.
  std::vector<std::string> absent;
  // Its contents run apart: started, they go on until they end.
  bool apart = false;
  PhGraphMode mode = PhGraphMode::Started;
  // What the model calls each node of its contents, by the node's own id.
  std::unordered_map<std::string, std::string> modelIds;
};

PhGraphPartNode::PhGraphPartNode()
    : PhStartableNode(kDefaultName), _impl(std::make_unique<Impl>()) {
  clearContents();
}

PhGraphPartNode::~PhGraphPartNode() {
  if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>())
    runs->setInstance(*this, {}, {}, {});
}

std::string PhGraphPartNode::modelIdOf(const std::string &own) const {
  const auto found = _impl->modelIds.find(own);
  return found == _impl->modelIds.end() ? std::string() : found->second;
}

const std::string &PhGraphPartNode::asset() const { return _impl->asset; }

void PhGraphPartNode::setAsset(const std::string &graph) {
  // By its id, which stays when the file is moved or renamed.
  auto *graphs = graph.empty() ? nullptr : library();
  const std::string known = graphs ? graphs->find(graph)->assetId : "";
  const std::string &id = known.empty() ? graph : known;
  if (_impl->asset == id)
    return;
  const std::string former = std::exchange(_impl->asset, id);
  _impl->built = false;
  // Out of a graph it is being read from a file, which says its name.
  if (auto *known = this->graph() ? library() : nullptr)
    setName(known->nameFor(name(), kDefaultName, former, id));
  if (this->graph())
    this->graph()->refreshParts();
  notifyPropertyChanged("graph");
}

PhGraphMode PhGraphPartNode::mode() const { return _impl->mode; }

void PhGraphPartNode::setMode(PhGraphMode mode) {
  if (_impl->mode == mode || (mode == PhGraphMode::Started && !isPlayed()))
    return;
  _impl->mode = mode;
  _impl->built = false;
  if (graph())
    graph()->refreshParts();
  notifyPropertyChanged("mode");
}

const std::shared_ptr<const PhGraphDefinition> &
PhGraphPartNode::definition() const {
  return _impl->definition;
}

std::string PhGraphPartNode::graphOptions() const {
  return PhGraphLibrary::choices(graph() ? graph()->family() : std::string());
}

PhDiagnostic PhGraphPartNode::status() const {
  if (_impl->asset.empty())
    return PhDiagnostic::info(isPlayed() ? "Choose a graph."
                                         : "Choose a shader function.");
  if (!_impl->error.empty())
    return PhDiagnostic::error(_impl->error);
  if (!_impl->absent.empty())
    return PhDiagnostic::warning(
        "The graph no longer has: " + listed(_impl->absent) +
        ". Move or remove what is wired there.");
  return PhDiagnostic::ok({});
}

void PhGraphPartNode::setGraph(PhGraph *graph) {
  PhContainerNode::setGraph(graph);
  if (!isPlayed())
    _impl->mode = PhGraphMode::Always;
  // Out of a graph it was not brought up to date.
  auto *graphs = library();
  if (graph &&
      (!_impl->built || (graphs && !_impl->asset.empty() &&
                         graphs->stampOf(_impl->asset) != _impl->stamp)))
    build();
}

void PhGraphPartNode::readPins() {
  auto *graphs = library();
  if (!graphs || _impl->asset.empty())
    return;
  _impl->definition = graphs->latest(_impl->asset);
  if (_impl->definition->error.empty())
    syncPins(PhAbsentPin::Keep);
}

bool PhGraphPartNode::refresh() {
  auto *graphs = library();
  // One going on goes by what it started with.
  if (!graph() || !graphs || isGoing())
    return false;
  if (_impl->built &&
      (_impl->asset.empty() || graphs->stampOf(_impl->asset) == _impl->stamp))
    return false;
  build();
  dropAbsentPins();
  return true;
}

bool PhGraphPartNode::isInsideItself(const std::string &assetId) const {
  for (const PhContainerNode *group = parent(); group; group = group->parent())
    if (const auto *part = dynamic_cast<const PhGraphPartNode *>(group);
        part && part->_impl->definition &&
        part->_impl->definition->assetId == assetId)
      return true;
  return false;
}

void PhGraphPartNode::syncPins(PhAbsentPin absent) {
  const PhGraphMode mode = _impl->mode;
  _impl->absent = syncStartPins(phRunInputs(mode), phRunOutputs(mode), absent);
}

void PhGraphPartNode::dropAbsentPins() {
  // Without its graph it keeps what it had.
  if (_impl->definition && !_impl->definition->assetId.empty() &&
      _impl->definition->error.empty())
    syncPins(PhAbsentPin::KeepWired);
}

void PhGraphPartNode::build() {
  _impl->built = true;
  clearSlots();
  clearContents();
  _impl->modelIds.clear();
  if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>())
    runs->setInstance(*this, {}, {}, {});
  // A start of one that cannot be made still fails, so it is not missed.
  _impl->apart = _impl->mode == PhGraphMode::Started;
  setExecutionPolicy(_impl->apart ? PhGraphExecutionPolicy::EveryFrame
                                  : PhGraphExecutionPolicy::OnInputChanged);
  auto *graphs = library();
  _impl->error.clear();
  _impl->definition = graphs && !_impl->asset.empty()
                          ? graphs->find(_impl->asset)
                          : std::make_shared<const PhGraphDefinition>();
  _impl->stamp = graphs ? graphs->stampOf(_impl->asset) : 0;
  const PhGraphDefinition &definition = *_impl->definition;
  if (_impl->asset.empty())
    return;
  _impl->error = definition.error;
  // Gone for now, perhaps: the pins and what is wired to them stay.
  if (!_impl->error.empty())
    return;
  if (definition.family.empty() != isPlayed()) {
    _impl->error = "\"" + definition.name +
                   (isPlayed() ? "\" is a part of shaders, and does not play."
                               : "\" plays: a shader is made of shader "
                                 "functions.");
    return;
  }
  if (isInsideItself(definition.assetId)) {
    _impl->error = "\"" + definition.name +
                   "\" has itself inside it, which would never end.";
    return;
  }

  syncPins(PhAbsentPin::Keep);
  makeContents();
  contentsAreNew();
  notifyPropertyChanged("status");
}

void PhGraphPartNode::makeContents() {
  const PhGraphDefinition &definition = *_impl->definition;
  _impl->modelIds.clear();
  if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>()) {
    const PhArchive *graphId = definition.archive.find("id");
    const PhGraph *outer = graph();
    runs->setInstance(
        *this, definition.assetId,
        graphId && graphId->isString() ? graphId->asString() : std::string(),
        (outer && !outer->name().empty() ? outer->name() + " › " : "") +
            name());
  }
  PhArchive archive = definition.archive;
  for (auto &[model, own] : PhIdRemap::freshen(archive))
    _impl->modelIds.emplace(std::move(own), model);
  PhGraphArchive::fillGroup(*this, archive);
  // What is wrong in a part of it is wrong with it.
  for (const auto *node : std::as_const(*this).container().nodes())
    if (const auto *part = dynamic_cast<const PhGraphPartNode *>(node);
        part && _impl->error.empty() && !part->_impl->error.empty())
      _impl->error = part->name() + ": " + part->_impl->error;
  bindFaces();
}

// ------------------------------------------------------------------ Runs

bool PhGraphPartNode::runsApart() const {
  // Asked while it is being made, by what it is made of.
  return _impl && _impl->apart;
}

const PhGraphSignature &PhGraphPartNode::signature() const {
  static const PhGraphSignature kNone;
  return _impl->definition ? _impl->definition->signature : kNone;
}

uint64_t PhGraphPartNode::pulses(const std::string &output) const {
  const PhGraphPort *port = nullptr;
  if (runsApart())
    port = findOutput(output);
  else
    for (const auto *node : container().nodes())
      if (!port)
        port = dynamic_cast<const PhGraphOutputNode *>(node)
                   ? node->findInput(output)
                   : nullptr;
  return port && port->isExec() ? port->revision() : 0;
}

void PhGraphPartNode::process() {
  if (runsApart())
    processSession();
}

std::string PhGraphPartNode::whyNotStart() const {
  if (_impl->asset.empty())
    return "it has no graph to run";
  return _impl->error;
}

void PhGraphPartNode::renew() {
  clearSlots();
  auto former = takeContents();
  makeContents();
  letGo(std::move(former));
}

// What was saved or chosen meanwhile.
void PhGraphPartNode::ended() {
  if (auto *graphs = library();
      graphs && graph() &&
      (!_impl->built || graphs->stampOf(_impl->asset) != _impl->stamp))
    graph()->refreshParts();
}

const PhGraphParameter *PhGraphPartNode::input(const std::string &name) const {
  return signature().input(name);
}

PH_REGISTRATION {
  PhEnum<PhGraphMode>("GraphMode")
      .module("Graph")
      .value("Started", PhGraphMode::Started)
      .value("Always", PhGraphMode::Always);

  PhType<PhGraphPartNode>("GraphPartNode")
      .module("Graph")
      .constructor<>()
      .base<PhStartableNode>()
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::GraphFamily, "*")
      .typeMeta(PhMeta::Label, "Graph")
      .typeMeta(PhMeta::Description,
                "A Graph of the project as one node, or in a shader graph a "
                "shader function: what its Graph Input and Outputs declare are "
                "the pins. Every node that is it follows it as it is saved.")
      .method("graphOptions", &PhGraphPartNode::graphOptions)
      .meta(PhMeta::ReadOnly)
      .property("graph", &PhGraphPartNode::asset, &PhGraphPartNode::setAsset)
      .meta(PhMeta::OptionsMethod, "graphOptions")
      .meta(PhMeta::NewAsset, "GraphResource")
      .meta(PhMeta::Description, "The Graph this node is.")
      .readOnlyProperty("isPlayed", &PhGraphPartNode::isPlayed)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether its graph is one that plays, rather than one that is "
            "made into a shader.")
      .property("mode", &PhGraphPartNode::mode, &PhGraphPartNode::setMode)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Description,
            "Started: `start` runs the Graph until its Graph Output "
            "finishes, stepped every frame meanwhile, and `cancel` ends it. "
            "Always: it steps with this graph every frame, as if its nodes "
            "were here.")
      .readOnlyProperty("status", &PhGraphPartNode::status)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.");
}

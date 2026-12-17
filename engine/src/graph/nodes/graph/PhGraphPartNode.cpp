#include "graph/nodes/graph/PhGraphPartNode.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "graph/run/PhGraphTask.hpp"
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
  auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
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
  PhGraphPartMode mode = PhGraphPartMode::Started;
  PhGraphSource source = PhGraphSource::Embedded;
  // What the model calls each node of its contents, by the node's own id.
  std::unordered_map<std::string, std::string> modelIds;
};

PhGraphPartNode::PhGraphPartNode()
    : PhStartableNode(kDefaultName), _impl(std::make_unique<Impl>()) {
  becomeEmbedded();
}

void PhGraphPartNode::becomeEmbedded() {
  _impl->source = PhGraphSource::Embedded;
  _impl->apart = true;
  _impl->built = true;
  _impl->error.clear();
  _impl->absent.clear();
  _impl->definition.reset();
  _impl->modelIds.clear();
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  // What it starts with; a file's take their place as it is read.
  if (!inputNode())
    makeOwnContents();
  declareOwnContents(PhAbsentPin::KeepWired);
}

PhGraphSource PhGraphPartNode::source() const { return _impl->source; }

void PhGraphPartNode::setSource(PhGraphSource source) {
  if (_impl->source == source || isGoing())
    return;
  if (source == PhGraphSource::Embedded) {
    if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>())
      runs->setInstance(*this, {}, {}, {});
    // Its Graph's nodes become its own, under the ids they have here.
    _impl->asset.clear();
    becomeEmbedded();
    notifyPropertyChanged("graph");
  } else {
    _impl->source = source;
    _impl->built = false;
    clearSlots();
    clearContents();
    if (getGraph())
      build();
  }
  notifyPropertyChanged("source");
  notifyPropertyChanged("status");
}

PhGraphPartNode::~PhGraphPartNode() {
  if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>())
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
  if (isEmbedded()) {
    // Read from a file, what it has comes from the Graph.
    if (id.empty())
      return;
    _impl->source = PhGraphSource::Asset;
    clearSlots();
    clearContents();
    notifyPropertyChanged("source");
  }
  const std::string former = std::exchange(_impl->asset, id);
  _impl->built = false;
  // Out of a graph it is being read from a file, which says its name.
  if (auto *known = getGraph() ? library() : nullptr)
    setName(known->nameFor(getName(), kDefaultName, former, id));
  if (getGraph())
    getGraph()->refreshParts();
  notifyPropertyChanged("graph");
}

PhGraphPartMode PhGraphPartNode::mode() const { return _impl->mode; }

void PhGraphPartNode::setMode(PhGraphPartMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  _impl->built = false;
  if (getGraph())
    getGraph()->refreshParts();
  notifyPropertyChanged("mode");
}

const std::shared_ptr<const PhGraphDefinition> &
PhGraphPartNode::definition() const {
  return _impl->definition;
}

std::string PhGraphPartNode::graphChoices() const {
  return PhGraphLibrary::choices();
}

PhDiagnostic PhGraphPartNode::status() const {
  if (isEmbedded())
    return ownContentsStatus();
  if (_impl->asset.empty())
    return PhDiagnostic::info("Choose a graph.");
  if (!_impl->error.empty())
    return PhDiagnostic::error(_impl->error);
  if (!_impl->absent.empty())
    return PhDiagnostic::warning(
        "The graph no longer has: " + listed(_impl->absent) +
        ". Move or remove what is wired there.");
  return PhDiagnostic::ok({});
}

void PhGraphPartNode::setGraph(PhGraph *graph) {
  PhGroupNode::setGraph(graph);
  // Out of a graph it was not brought up to date.
  auto *graphs = library();
  if (graph && !isEmbedded() &&
      (!_impl->built || (graphs && !_impl->asset.empty() &&
                         graphs->stampOf(_impl->asset) != _impl->stamp)))
    build();
}

void PhGraphPartNode::readPins() {
  auto *graphs = library();
  if (!graphs || isEmbedded() || _impl->asset.empty())
    return;
  _impl->definition = graphs->latest(_impl->asset);
  if (_impl->definition->error.empty())
    syncPins(PhAbsentPin::Keep);
}

bool PhGraphPartNode::refresh() {
  auto *graphs = library();
  // One going on goes by what it started with.
  if (!getGraph() || !graphs || isGoing() || isEmbedded())
    return false;
  if (_impl->built &&
      (_impl->asset.empty() || graphs->stampOf(_impl->asset) == _impl->stamp))
    return false;
  build();
  dropAbsentPins();
  return true;
}

bool PhGraphPartNode::isInsideItself(const std::string &assetId) const {
  for (const PhGroupNode *group = getParent(); group;
       group = group->getParent())
    if (const auto *part = dynamic_cast<const PhGraphPartNode *>(group);
        part && part->_impl->definition &&
        part->_impl->definition->assetId == assetId)
      return true;
  return false;
}

void PhGraphPartNode::syncPins(PhAbsentPin absent) {
  const PhGraphPartMode mode = _impl->mode;
  _impl->absent = syncTaskPins(phRunInputs(mode), phRunOutputs(mode), absent);
}

void PhGraphPartNode::dropAbsentPins() {
  // Without its graph it keeps what it had.
  if (!isEmbedded() && _impl->definition &&
      !_impl->definition->assetId.empty() && _impl->definition->error.empty())
    syncPins(PhAbsentPin::KeepWired);
}

void PhGraphPartNode::build() {
  _impl->built = true;
  clearSlots();
  clearContents();
  _impl->modelIds.clear();
  if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>())
    runs->setInstance(*this, {}, {}, {});
  // A start of one that cannot be made still fails, so it is not missed.
  _impl->apart = _impl->mode == PhGraphPartMode::Started;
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
  if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>()) {
    const PhArchive *graphId = definition.archive.find("id");
    const PhGraph *outer = getGraph();
    runs->setInstance(
        *this, definition.assetId,
        graphId && graphId->isString() ? graphId->asString() : std::string(),
        (outer && !outer->getName().empty() ? outer->getName() + " › " : "") +
            getName());
  }
  PhArchive archive = definition.archive;
  for (auto &[model, own] : PhIdRemap::freshen(archive))
    _impl->modelIds.emplace(std::move(own), model);
  PhGraphArchive::fillGroup(*this, archive);
  // What is wrong in a part of it is wrong with it.
  for (const auto *node : std::as_const(*this).container().getNodes())
    if (const auto *part = dynamic_cast<const PhGraphPartNode *>(node);
        part && _impl->error.empty() && !part->_impl->error.empty())
      _impl->error = part->getName() + ": " + part->_impl->error;
  bindFaces();
}

// ------------------------------------------------------------------ Runs

bool PhGraphPartNode::runsApart() const {
  // Asked while it is being made, by what it is made of.
  return _impl && _impl->apart;
}

const PhGraphSignature &PhGraphPartNode::signature() const {
  static const PhGraphSignature kNone;
  if (isEmbedded())
    return ownSignature();
  return _impl->definition ? _impl->definition->signature : kNone;
}

// Read back, its pins are the file's: the declarations only tie them inside.
void PhGraphPartNode::rebindInterface() {
  if (isEmbedded())
    declareOwnContents(PhAbsentPin::Keep);
  else
    PhStartableNode::rebindInterface();
}

// Out of what it is being read from, a Graph Input says nothing yet.
void PhGraphPartNode::contentsDeclared() {
  if (isEmbedded() && !isGoing())
    declareOwnContents(PhAbsentPin::KeepWired);
}

void PhGraphPartNode::pulse(const std::string &input) {
  auto *port = findInput(input);
  if (runsApart()) {
    PhStartableNode::pulse(input);
    return;
  }
  if (!port || !port->isExec() || !isStarted())
    return;
  // Nothing of what it is listens to its own pins: a wire is led through them.
  if (auto *graph = inputNode())
    graph->trigger(input);
}

uint64_t PhGraphPartNode::pulses(const std::string &output) const {
  const PhGraphPort *port = nullptr;
  if (runsApart())
    port = findOutput(output);
  else
    for (const auto *node : container().getNodes())
      if (!port)
        port = dynamic_cast<const PhGraphOutputNode *>(node)
                   ? node->findInput(output)
                   : nullptr;
  return port && port->isExec() ? port->revision() : 0;
}

void PhGraphPartNode::process() {
  if (runsApart())
    processTask();
}

std::string PhGraphPartNode::whyNotStart() const {
  if (isEmbedded())
    return {};
  if (_impl->asset.empty())
    return "it has no graph to run";
  return _impl->error;
}

void PhGraphPartNode::renew() {
  if (isEmbedded())
    return;
  clearSlots();
  auto former = takeContents();
  makeContents();
  letGo(std::move(former));
}

// What was saved or chosen meanwhile.
void PhGraphPartNode::ended() {
  if (auto *graphs = library();
      graphs && getGraph() && !isEmbedded() &&
      (!_impl->built || graphs->stampOf(_impl->asset) != _impl->stamp))
    getGraph()->refreshParts();
}

const PhGraphParameter *PhGraphPartNode::input(const std::string &name) const {
  return signature().input(name);
}

PH_REGISTRATION {
  PhEnum<PhGraphPartMode>("GraphPartMode")
      .module("Graph")
      .value("Started", PhGraphPartMode::Started)
      .value("Always", PhGraphPartMode::Always);

  PhEnum<PhGraphSource>("GraphSource")
      .module("Graph")
      .value("Asset", PhGraphSource::Asset)
      .value("Embedded", PhGraphSource::Embedded);

  PhType<PhGraphPartNode>("GraphPartNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhStartableNode>()
      .type_meta(PhMeta::Category, "Graph")
      .type_meta("label", std::string("Graph"))
      .type_meta(PhMeta::Description,
                 "A Graph as one node: what its Graph Input and Outputs "
                 "declare are the pins. Embedded, it is written in place: open "
                 "it to wire what it does from its Graph Input's `started` to "
                 "its Graph Output's `finish`. Asset, it is a Graph of the "
                 "project, and every node that is that Graph follows it as it "
                 "is saved.")
      .method("graphChoices", &PhGraphPartNode::graphChoices)
      .meta(PhMeta::ReadOnly, true)
      // Before "graph": read back, the one says what the other means.
      .property("source", &PhGraphPartNode::source, &PhGraphPartNode::setSource)
      .meta(PhMeta::Description,
            "Embedded: the Graph is written in this node and saved with it. "
            "Asset: it is a Graph of the project.")
      .property("graph", &PhGraphPartNode::asset, &PhGraphPartNode::setAsset)
      .meta("options_method", "graphChoices")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Asset")
      .meta(PhMeta::Description, "The Graph this node is.")
      .property("mode", &PhGraphPartNode::mode, &PhGraphPartNode::setMode)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals, "Asset")
      .meta(PhMeta::Description,
            "Started: `start` runs the Graph until its Graph Output "
            "finishes, stepped every frame meanwhile, and `cancel` ends it. "
            "Always: it steps with this graph every frame, as if its nodes "
            "were here.")
      .readonly_property("status", &PhGraphPartNode::status)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.");
}

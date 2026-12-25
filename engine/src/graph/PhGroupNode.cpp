#include "graph/PhGroupNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

struct PhGroupNode::Impl {
  PhGraphMode mode = PhGraphMode::Always;
};

PhGroupNode::PhGroupNode() : PhGroupNode("Group") {}

PhGroupNode::PhGroupNode(const std::string &name)
    : PhStartableNode(name), _impl(std::make_unique<Impl>()) {
  // What it starts with; a file's take their place as it is read.
  makeOwnContents();
  declareOwnContents(PhAbsentPin::Remove);
}

PhGroupNode::~PhGroupNode() = default;

PhGraphMode PhGroupNode::mode() const { return _impl->mode; }

void PhGroupNode::setMode(PhGraphMode mode) {
  if (_impl->mode == mode || isGoing() ||
      (mode == PhGraphMode::Started && !isPlayed()))
    return;
  _impl->mode = mode;
  setExecutionPolicy(mode == PhGraphMode::Started
                         ? PhGraphExecutionPolicy::EveryFrame
                         : PhGraphExecutionPolicy::OnInputChanged);
  declareOwnContents(PhAbsentPin::KeepWired);
  notifyPropertyChanged("mode");
  notifyPropertyChanged("status");
}

void PhGroupNode::setGraph(PhGraph *graph) {
  PhStartableNode::setGraph(graph);
  if (isPlayed())
    return;
  setMode(PhGraphMode::Always);
  // Its pins are of the shader's types now.
  declareOwnContents(PhAbsentPin::Keep);
}

bool PhGroupNode::runsApart() const {
  // Asked while it is being made, by what it is made of.
  return _impl && _impl->mode == PhGraphMode::Started;
}

std::vector<std::string_view> PhGroupNode::runInputs() const {
  return phRunInputs(_impl->mode);
}

std::vector<std::string_view> PhGroupNode::runOutputs() const {
  return phRunOutputs(_impl->mode);
}

PhDiagnostic PhGroupNode::status() const {
  return ownContentsStatus(runsApart());
}

void PhGroupNode::process() {
  if (runsApart())
    processSession();
}

void PhGroupNode::rebindInterface() { declareOwnContents(PhAbsentPin::Keep); }

void PhGroupNode::contentsDeclared() {
  if (!isGoing())
    declareOwnContents(PhAbsentPin::KeepWired);
}

PH_REGISTRATION {
  PhType<PhGroupNode>("GroupNode")
      .module("Graph")
      .constructor<>()
      .base<PhStartableNode>()
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::GraphFamily, "*")
      .typeMeta(PhMeta::Label, "Group")
      .typeMeta(PhMeta::Description,
                "A graph written in place: what its Graph Input and Outputs "
                "declare are the pins. Always, it steps with this graph as if "
                "its nodes were here. Started, `start` runs it from its Graph "
                "Input's `started` to its Graph Output's `finish`, and "
                "`cancel` lets it clean up from `stopping` first. Extract as "
                "Graph makes it a Graph of the project.")
      .readOnlyProperty("isPlayed", &PhGroupNode::isPlayed)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether its graph is one that plays, rather than one that is "
            "made into a shader.")
      .property("mode", &PhGroupNode::mode, &PhGroupNode::setMode)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Description,
            "Always: it steps with this graph every frame, as if its nodes "
            "were here. Started: `start` runs it until its Graph Output "
            "finishes, stepped every frame meanwhile, and `cancel` ends it.")
      .readOnlyProperty("status", &PhGroupNode::status)
      .meta(PhMeta::Description, "Whether it can run as it is.");
}

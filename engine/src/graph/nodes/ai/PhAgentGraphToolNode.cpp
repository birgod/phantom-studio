#include "graph/nodes/ai/PhAgentGraphToolNode.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/ai/PhAgentLinks.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "reflection/PhReflection.hpp"

#include <stdexcept>
#include <utility>

namespace {

constexpr const char *kDefaultName = "Graph Tool";

std::shared_ptr<const PhGraphDefinition> graphOf(const std::string &asset) {
  auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
  return runs && !asset.empty() ? runs->library().find(asset) : nullptr;
}

} // namespace

struct PhAgentGraphToolNode::Impl {
  std::string asset;
  // Keeps it read, with what it draws on loaded.
  std::shared_ptr<void> held;

  void hold(bool loaded) {
    auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
    held = loaded && runs && !asset.empty() ? runs->hold(asset) : nullptr;
  }
};

PhAgentGraphToolNode::PhAgentGraphToolNode() : _impl(std::make_unique<Impl>()) {
  setName(kDefaultName);
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addInput("agent", kPhAgentLinkType);
}

PhAgentGraphToolNode::~PhAgentGraphToolNode() = default;

const std::string &PhAgentGraphToolNode::asset() const { return _impl->asset; }

void PhAgentGraphToolNode::setAsset(const std::string &graph) {
  const auto chosen = graphOf(graph);
  // By its id, which stays when the file is moved or renamed.
  const std::string &id =
      chosen && !chosen->assetId.empty() ? chosen->assetId : graph;
  if (_impl->asset == id)
    return;
  const std::string former = std::exchange(_impl->asset, id);
  // The agent calls it by this name. Out of a graph it is being read from a
  // file, which says its name.
  auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
  if (runs && this->graph())
    setName(runs->library().nameFor(name(), kDefaultName, former, id));
  _impl->hold(isLoaded());
  notifyPropertyChanged("graph");
}

std::string PhAgentGraphToolNode::graphOptions() const {
  return PhGraphLibrary::choices();
}

PhDiagnostic PhAgentGraphToolNode::status() const {
  const auto graph = graphOf(_impl->asset);
  if (!graph)
    return PhDiagnostic::info("Choose a graph.");
  if (!graph->error.empty())
    return PhDiagnostic::error(graph->error);
  if (graph->signature.description.empty())
    return PhDiagnostic::warning(
        "Say what the graph does in its Graph Input's description: the agent "
        "goes by it.");
  return PhDiagnostic::ok({});
}

std::optional<PhToolCatalog::Tool>
PhAgentGraphToolNode::tool(std::stop_token stop) const {
  if (status().severity == PhSeverity::Error)
    return std::nullopt;
  const auto graph = graphOf(_impl->asset);
  if (!graph)
    return std::nullopt;
  PhToolCatalog::Tool tool;
  tool.name = phAgentKey(name());
  tool.description = graph->signature.description;
  std::string gives;
  for (const auto &output : graph->signature.outputs)
    if (!output.isExec())
      gives +=
          (gives.empty() ? "" : ", ") + output.name +
          (output.description.empty() ? "" : " (" + output.description + ")");
  if (!gives.empty())
    tool.description +=
        (tool.description.empty() ? "Gives " : "\nGives ") + gives + ".";
  tool.inputSchema = phParameterSchema(graph->signature.inputs);
  tool.readOnly = true; // wired in by the person who built the graph
  tool.handler = [asset = _impl->asset, held = _impl->held,
                  stop = std::move(stop)](const PhArchive &args) {
    auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
    if (!runs)
      throw std::runtime_error("the engine is not running");
    const PhGraphRunInfo run = runs->runHere(
        asset, phValueFromJson(args.toJson()).value_or(PhVariant()), stop);
    if (run.state != PhGraphRunState::Succeeded)
      throw std::runtime_error(
          (run.nodeName.empty() ? "" : run.nodeName + ": ") + run.error);
    return phValueToArchive(run.output);
  };
  return tool;
}

void PhAgentGraphToolNode::onLoad() {
  PhGraphNode::onLoad();
  _impl->hold(true);
}

void PhAgentGraphToolNode::onUnload() {
  _impl->hold(false);
  PhGraphNode::onUnload();
}

PH_REGISTRATION {
  PhType<PhAgentGraphToolNode>("AgentGraphToolNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Label, "Graph Tool")
      .type_meta(PhMeta::Description,
                 "A Graph as a tool "
                 "of an Agent: wire `agent` to the Agent's `agent` output. The "
                 "graph's Graph Input says what it is for and what it takes; "
                 "a call runs it and is answered with its outputs.")
      .property("graph", &PhAgentGraphToolNode::asset,
                &PhAgentGraphToolNode::setAsset)
      .meta(PhMeta::OptionsMethod, "graphOptions")
      .meta(PhMeta::NewAsset, "GraphResource")
      .meta(PhMeta::Description, "The graph the agent can call.")
      .method("graphOptions", &PhAgentGraphToolNode::graphOptions)
      .meta(PhMeta::ReadOnly)
      .readonly_property("status", &PhAgentGraphToolNode::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the agent can call it.");
}

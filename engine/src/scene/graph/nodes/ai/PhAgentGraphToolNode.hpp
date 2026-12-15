#pragma once

#include "ai/PhToolCatalog.hpp"
#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <optional>
#include <stop_token>
#include <string>

// Another graph of the project as a tool of an Agent: wire `agent` to an
// Agent's `agent` output, and it sees a tool under this node's name, described
// as the graph describes itself -- its Graph Input's description and inputs.
// A call runs the graph to its end (PhGraphRunServer) and is answered with its
// outputs; the agent stopping ends it, a Task once it has cleaned up.
class PH_API PhAgentGraphToolNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentGraphToolNode();
  ~PhAgentGraphToolNode() override;

  // By its asset's id, or its path.
  const std::string &asset() const;
  void setAsset(const std::string &graph);
  std::string graphChoices() const;
  PhDiagnostic status() const;

  // The tool for one run of the agent, whose calls end with `stop`; none when
  // the graph is not one to call. It may outlive this node.
  std::optional<PhToolCatalog::Tool> tool(std::stop_token stop) const;

  void process() override {}

protected:
  void onLoad() override;
  void onUnload() override;
};

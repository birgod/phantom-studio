#pragma once

#include "ai/PhToolCatalog.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <stop_token>
#include <string>
#include <vector>

class PhMcpConnectionResource;

// An MCP server's tools as one run of an Agent takes them: which server and
// which of its tools. Listed on the run's worker -- starting a server takes
// seconds, the graph does not wait for it.
struct PhMcpToolSource {
  std::shared_ptr<PhMcpConnectionResource> server;
  std::vector<std::string> only; // empty: all the server allows
};

// The tools of `source` for an agent: each calls the server and is answered
// with what it gives, pictures and all. Empty with `error` when the server
// cannot be reached. Calls end with `stop`.
PH_API std::vector<PhToolCatalog::Tool>
phMcpAgentTools(const PhMcpToolSource &source, std::string &error,
                std::stop_token stop);

// An MCP server's tools as tools of an Agent: wire `agent` to the Agent's
// `agent` output. The server is an MCP Server asset; `tools` narrows what this
// agent may use of what the asset allows.
class PH_API PhMcpToolsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMcpToolsNode();
  ~PhMcpToolsNode() override;

  PhRef<PhMcpConnectionResource> server() const;
  void setServer(PhRef<PhMcpConnectionResource> server);
  const std::vector<std::string> &tools() const;
  void setTools(const std::vector<std::string> &tools);
  std::string toolChoices() const;
  PhDiagnostic status() const;

  // What a run of the agent takes; null server when none is chosen.
  PhMcpToolSource source() const;

  void process() override {}
};

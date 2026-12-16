#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>
#include <string>

class PhMcpConnectionResource;

// Calls one tool of an MCP server when triggered, the way an HTTP Request
// calls an address. `arguments` is the call's JSON object, and may have holes
// ({"path": {{file}}}), each an input of its name; an `arguments` input that
// carries an object stands in for it. Outputs: "result" (json: the tool's
// structured content, or its text -- read as JSON when it is), "text", "error",
// "done" and "failed" (exec). A tool that says it failed fires `failed`.
class PH_API PhMcpCallNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMcpCallNode();
  ~PhMcpCallNode() override;

  PhRef<PhMcpConnectionResource> server() const;
  void setServer(PhRef<PhMcpConnectionResource> server);
  const std::string &tool() const;
  void setTool(const std::string &tool);
  const std::string &arguments() const;
  void setArguments(const std::string &arguments);
  std::string toolChoices() const;
  PhDiagnostic status() const;

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};

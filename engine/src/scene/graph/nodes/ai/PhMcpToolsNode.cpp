#include "scene/graph/nodes/ai/PhMcpToolsNode.hpp"

#include "ai/PhMcpClient.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ai/PhMcpConnectionResource.hpp"
#include "scene/graph/nodes/ai/PhAgentLinks.hpp"

#include <algorithm>
#include <stdexcept>

std::vector<PhToolCatalog::Tool> phMcpAgentTools(const PhMcpToolSource &source,
                                                 std::string &error,
                                                 std::stop_token stop) {
  error.clear();
  if (!source.server)
    return {};
  const auto listed = source.server->tools(error);
  if (!error.empty()) {
    error = source.server->getName() + ": " + error;
    return {};
  }
  std::vector<PhToolCatalog::Tool> tools;
  for (const auto &mcp : listed) {
    if (!source.only.empty() &&
        std::find(source.only.begin(), source.only.end(), mcp.name) ==
            source.only.end())
      continue;
    PhToolCatalog::Tool tool;
    tool.name = phAgentKey(mcp.name);
    tool.description = mcp.description.empty() ? mcp.title : mcp.description;
    tool.inputSchema = mcp.inputSchema;
    tool.readOnly = true; // wired in by the person who built the graph
    tool.handler = [server = source.server, name = mcp.name,
                    stop](const PhArchive &args) {
      std::string why;
      auto client = server->client(why);
      if (!client)
        throw std::runtime_error(why);
      const PhArchive result = client->call(name, args, why, stop);
      if (!why.empty())
        throw std::runtime_error(why);
      if (result.value("isError", false))
        throw std::runtime_error(phMcpResultText(result));
      // Content blocks, as the agent takes a tool's text and pictures.
      if (result["content"].isArray())
        return result;
      return PhArchive::object(
          {{"content", PhArchive::array({PhArchive::object(
                           {{"type", "text"},
                            {"text", phMcpResultValue(result).toJson()}})})}});
    };
    tools.push_back(std::move(tool));
  }
  return tools;
}

struct PhMcpToolsNode::Impl {
  PhRef<PhMcpConnectionResource> server;
  std::vector<std::string> tools;
};

PhMcpToolsNode::PhMcpToolsNode() : _impl(std::make_unique<Impl>()) {
  setName("MCP Tools");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addInput("agent", kPhAgentLinkType);
}

PhMcpToolsNode::~PhMcpToolsNode() = default;

PhRef<PhMcpConnectionResource> PhMcpToolsNode::server() const {
  return _impl->server.shared();
}
void PhMcpToolsNode::setServer(PhRef<PhMcpConnectionResource> server) {
  if (_impl->server.shared() == server.shared())
    return;
  _impl->server = server.shared();
  notifyPropertyChanged("server");
}

const std::vector<std::string> &PhMcpToolsNode::tools() const {
  return _impl->tools;
}
void PhMcpToolsNode::setTools(const std::vector<std::string> &tools) {
  if (_impl->tools == tools)
    return;
  _impl->tools = tools;
  notifyPropertyChanged("tools");
}

std::string PhMcpToolsNode::toolChoices() const {
  const auto server = _impl->server.shared();
  return server ? server->allowedToolChoices() : std::string();
}

PhDiagnostic PhMcpToolsNode::status() const {
  const auto server = _impl->server.shared();
  if (!server)
    return PhDiagnostic::info("Choose an MCP Server asset.");
  return server->getStatus();
}

PhMcpToolSource PhMcpToolsNode::source() const {
  return {_impl->server.shared(), _impl->tools};
}

PH_REGISTRATION {
  PhType<PhMcpToolsNode>("McpToolsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("MCP Tools"))
      .type_meta(PhMeta::Description,
                 "An MCP server's tools as tools of an Agent: wire `agent` to "
                 "the Agent's `agent` output. The server is an MCP Server "
                 "asset.")
      .property("server", &PhMcpToolsNode::server, &PhMcpToolsNode::setServer)
      .meta(PhMeta::Description, "The MCP Server asset whose tools it gives.")
      .property("tools", &PhMcpToolsNode::tools, &PhMcpToolsNode::setTools)
      .meta("options_method", "toolChoices")
      .meta(PhMeta::Description,
            "The ones this agent may use, by name. Empty: all the asset "
            "allows.")
      .method("toolChoices", &PhMcpToolsNode::toolChoices)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The server's tools, as last listed.")
      .readonly_property("status", &PhMcpToolsNode::status)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How the server's connection is.");
}

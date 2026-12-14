#pragma once

#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhToolCatalog;
class PhRpcTransport;

// Which front end the endpoint is served for (PhMcpSettings says whether each
// serves it, and what the runtime's lets a caller do).
enum class PhMcpHost { Editor, Runtime };

// What a caller that is not an agent the engine launched may do besides look.
struct PhMcpAccess {
  bool actions = true; // object_call of a method that changes something
  bool edits = true;   // object_set, object_set_many, command_execute
  // Open, close or make a project (PhMeta::ChangesProject). Never on the
  // runtime's: a show machine's project is not swapped from outside.
  bool projects = true;
};

// Model Context Protocol server. Exposes the engine's PhToolCatalog to external
// AI tools over a JSON-RPC transport. Built
// on PhJsonRpcPeer; stdio today, HTTP/SSE later. initialize() only prepares the
// catalog; serving is explicit so normal editor runs don't claim stdin.
class PH_API PhMcpServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMcpServer();
  ~PhMcpServer() override;

  PhMcpServer(const PhMcpServer &) = delete;
  PhMcpServer &operator=(const PhMcpServer &) = delete;

  bool initialize() override;
  void finalize() override;

  PhToolCatalog &catalog();

  // Require `Authorization: Bearer <token>` on HTTP requests. Empty (default)
  // disables auth (rely on the localhost bind). No effect on stdio.
  void setAuthToken(const std::string &token);
  const std::string &authToken() const;

  // Restrict which tools are listed and callable. Empty (default) exposes all
  // registered tools. Applies to every transport.
  void setToolAllowlist(const std::vector<std::string> &tools);

  // Set how tool handlers are executed. The editor passes a dispatcher that
  // marshals the call onto its GUI/runtime thread (and blocks until done) so
  // live-scene mutations stay on the owning thread. Default runs inline. The
  // dispatcher must run the task synchronously before returning.
  void setDispatcher(std::function<void(std::function<void()>)> dispatcher);

  // The calls an outside caller may make (agents the engine launched answer to
  // their own approval, AgentHooks). Refused calls answer as tool errors, and
  // tools that can only edit are not listed.
  void setAccess(PhMcpAccess access);

  // From now on serve as PhMcpSettings says for this front end, and again
  // whenever those settings change; tool calls run on the engine's update
  // thread (PhEngine::post). Called once by the editor or the runtime.
  void serveFor(PhMcpHost host);
  // Bring the endpoint in line with PhMcpSettings: start, move, or stop it.
  // Nothing before serveFor(). Stops only what the settings started.
  void applySettings();

  // Names the agent a request comes from (a CLI agent the engine launched).
  // Requests that name a registered agent also see its AgentHooks.
  static constexpr const char *kAgentHeader = "X-Phantom-Agent";

  // A tool only one agent sees -- the permission prompt a CLI asks through,
  // say. Answered on the HTTP thread rather than through the dispatcher: it
  // may wait for a person, and the dispatcher's thread is the one that person
  // is clicking on. `call` returns the MCP result ({ content, isError }).
  struct AgentTool {
    PhArchive spec; // { name, description, inputSchema }
    std::function<PhArchive(const PhArchive &arguments)> call;
  };
  // Runs in place of a tool call, the catalog's and the agent's own alike
  // (approval, transcript events). execute returns the MCP result and must
  // only be called synchronously.
  using ToolCallHandler = std::function<PhArchive(
      const std::string &name, const PhArchive &arguments,
      const std::function<PhArchive()> &execute)>;
  struct AgentHooks {
    std::vector<AgentTool> tools;
    ToolCallHandler toolCall; // null = calls run as they come
    bool catalog = true;      // false: the agent sees only its own tools
  };
  // Replaces the agent's hooks. A request naming an agent that is not (or no
  // longer) registered is refused rather than served as an anonymous one.
  void registerAgent(const std::string &agent, AgentHooks hooks);
  void unregisterAgent(const std::string &agent);

  // A tool's answer as MCP content: content blocks it made itself (an image)
  // pass through, anything else is its JSON as text.
  static PhArchive toolResult(const PhArchive &result);
  static PhArchive toolError(const std::string &message);

  // Begin serving MCP over a transport (takes ownership); starts the reader
  // loop on a background thread. Replaces any current stream session.
  void serve(std::unique_ptr<PhRpcTransport> transport);
  // Convenience: serve MCP over stdin/stdout (for being launched as a child).
  void serveStdio();
  // Serve MCP over HTTP (Streamable HTTP, POST /mcp). Hosts the server inside a
  // live process (e.g. the editor) so external tools operate the open project.
  // Returns false if the port could not be bound. Independent of serve().
  bool serveHttp(uint16_t port, const std::string &host = "127.0.0.1");
  void stop();
  bool isServing() const;

  // The bound HTTP port (resolves an ephemeral port 0 to the actual one), or 0
  // when not serving over HTTP.
  uint16_t httpPort() const;

  // Block the calling thread until the served transport closes (client
  // disconnect / stdin EOF). No-op if not serving.
  void wait();
};

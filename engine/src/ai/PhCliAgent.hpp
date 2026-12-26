#pragma once

#include "ai/PhAgentBackend.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhMcpServer.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class PhProcess;

// The base of agents that run as a child process: a CLI with its own agent
// loop, provided by a plugin. Holds what every such CLI needs and none of
// what tells them apart -- the process and its cancellation, and the way back
// to the engine's tools through PhMcpServer. A subclass speaks its CLI's
// protocol in runTurn(). Qt-free; meant to be called on a worker thread.
class PH_API PhCliAgent : public PhAgentBackend {
public:
  // How the CLI names the engine's MCP server in its config.
  static constexpr const char *kMcpServerName = "phantom";

  explicit PhCliAgent(std::string program);
  ~PhCliAgent() override;

  PhCliAgent(const PhCliAgent &) = delete;
  PhCliAgent &operator=(const PhCliAgent &) = delete;

  // The CLI to run; tests point it at a stand-in.
  void setProgram(const std::string &program) { _program = program; }
  const std::string &program() const { return _program; }
  // Where the CLI reaches the engine's tools. Null (default) uses the
  // engine's own PhMcpServer, serving HTTP on demand.
  void setMcpServer(PhMcpServer *server) { _mcpServer = server; }
  void setWorkingDirectory(const std::string &directory) {
    _workingDirectory = directory;
  }

  void setChatModel(std::shared_ptr<PhChatModel> model) override;
  // The CLI's model by name, for one turn run as a completion.
  void setModel(const std::string &model) { _model = model; }
  void setSystemPrompt(const std::string &prompt) override {
    _systemPrompt = prompt;
  }
  void setReplacesBuiltInAgent(bool replaces) override {
    _replacesBuiltInAgent = replaces;
  }
  void setApprovalCallback(ApprovalCallback callback) override {
    _approval = std::move(callback);
  }
  void setTools(PhAgentTools tools) override { _tools = std::move(tools); }

  // Ends the running turn by terminating the process; runTurn() then returns
  // without an Error.
  void cancel() override;

  // One turn as a completion, for a provider's complete(): the reply text
  // (streamed to onToken as it comes) and its token counts.
  PhAiResponse completeTurn(const PhAgentTurn &turn,
                            const PhAiProvider::TokenCallback &onToken = {});
  // A provider's complete() as one turn: the system messages are the prompt,
  // the rest of the conversation is said in the message with its pictures and
  // documents attached, and `request.stop` ends it.
  PhAiResponse complete(const PhAiRequest &request,
                        const PhAiProvider::TokenCallback &onToken = {});

protected:
  // A turn's events come from the reader and from MCP tool calls on the HTTP
  // thread. A tool call can outlive the turn, so the turn disconnects them on
  // the way out.
  class PH_API TurnEvents {
  public:
    explicit TurnEvents(EventCallback callback);
    ~TurnEvents();
    TurnEvents(const TurnEvents &) = delete;
    TurnEvents &operator=(const TurnEvents &) = delete;
    // Thread-safe; does nothing once the turn is over.
    EventCallback emitter() const;

  private:
    struct State;
    std::shared_ptr<State> _state;
  };

  const std::string &workingDirectory() const { return _workingDirectory; }
  // Where the process runs: the working directory, or for an agent that
  // replaces the built-in one, a place of its own.
  std::string launchDirectory() const;
  const std::string &model() const { return _model; }
  const std::string &systemPrompt() const { return _systemPrompt; }
  bool replacesBuiltInAgent() const { return _replacesBuiltInAgent; }
  const ApprovalCallback &approval() const { return _approval; }
  const PhAgentTools &tools() const { return _tools; }
  // Whether this call runs without asking: a read, or a tool of its own that
  // says so.
  bool isReadOnlyCall(const std::string &name, const PhArchive &args) const;
  // The tools a CLI can allow outright by name: the catalog's reads (when it
  // sees the catalog) and its own read-only tools.
  std::vector<std::string> readOnlyToolNames() const;
  bool cancelled() const { return _cancelled.load(); }
  // The turn is a complete(): nobody continues its conversation, so a CLI
  // that keeps conversations need not keep this one.
  bool isCompletion() const { return _completion; }

  // --- the engine's tools ---
  PhMcpServer *mcpServer() const;
  // Serves HTTP on demand. False only when there is a server that could not
  // be started; true with no server at all (the CLI runs without tools).
  bool prepareMcp();
  // Empty when the tools are not served over HTTP.
  std::string mcpUrl() const;
  // Registers this agent with the MCP server and returns the name it is under,
  // which the CLI sends in PhMcpServer::kAgentHeader: its own tools, whether
  // it sees the catalog, plus what the CLI's protocol needs (`protocolTools`,
  // a permission prompt). The name is made on first use and kept until
  // stopProcess(); calling again replaces the registration.
  const std::string &
  registerMcpAgent(std::vector<PhMcpServer::AgentTool> protocolTools = {},
                   PhMcpServer::ToolCallHandler toolCall = {});
  const std::string &mcpAgent() const { return _mcpAgent; }
  // The headers the CLI's requests carry: the server's token and this agent.
  PhArchive mcpHeaders() const;
  // For a CLI without a permission protocol of its own: every call is
  // approved here (reads go straight through) and reported to `emit` as a
  // ToolCall / ToolResult pair. Stops letting calls through when the turn is
  // cancelled.
  PhMcpServer::ToolCallHandler approvingToolCalls(EventCallback emit);

  // --- the process ---
  bool startProcess(
      const std::vector<std::string> &args,
      const std::vector<std::pair<std::string, std::string>> &envSet = {},
      const std::vector<std::string> &envUnset = {});
  std::shared_ptr<PhProcess> process() const;
  bool processRunning() const;
  // Terminates the process and unregisters the MCP agent.
  void stopProcess();
  // Keeps a line that is not the CLI's protocol: when it ends early, that is
  // where it says why. No more than a message can show.
  static void appendDiagnosticLine(std::string &diagnostics,
                                   const std::string &line);
  // A turn starts uncancelled.
  void beginTurn() { _cancelled.store(false); }

private:
  mutable std::mutex _procMutex; // guards _proc and _toolCallsOpen
  std::shared_ptr<PhProcess> _proc;
  std::shared_ptr<std::atomic<bool>> _toolCallsOpen;
  std::atomic<bool> _cancelled{false};
  std::string _program;
  PhMcpServer *_mcpServer = nullptr;
  std::string _workingDirectory;
  std::string _model;
  std::string _systemPrompt;
  bool _replacesBuiltInAgent = false;
  bool _completion = false;
  ApprovalCallback _approval;
  PhAgentTools _tools;
  std::string _mcpAgent;
};

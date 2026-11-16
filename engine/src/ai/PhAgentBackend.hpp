#pragma once

#include "ai/PhAgentAttachment.hpp"
#include "ai/PhToolCatalog.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

class PhChatModel;

// One thing that happens during an agent turn, reported as it runs.
struct PhAgentEvent {
  // AssistantDelta is an incremental chunk of the current assistant message;
  // AssistantText is a whole message. Retrieval carries the knowledge-base hits
  // injected into the turn (RAG). Usage reports token counts for the turn.
  enum class Type {
    AssistantText,
    AssistantDelta,
    Retrieval,
    ToolCall,
    ToolResult,
    Usage,
    Done,
    Error
  };
  Type type = Type::AssistantText;
  std::string text;          // AssistantText/Delta body / Error message
  std::string toolId;        // ToolCall / ToolResult; pairs the two
  std::string toolName;      // ToolCall / ToolResult
  nlohmann::json toolArgs;   // ToolCall
  nlohmann::json toolResult; // ToolResult result / Retrieval hits
  bool toolError = false;    // ToolResult
  int contextTokens = 0;     // Usage: what the model read for its last reply
  int outputTokens = 0;      // Usage: what it wrote this turn

  static PhAgentEvent error(std::string message) {
    PhAgentEvent e;
    e.type = Type::Error;
    e.text = std::move(message);
    return e;
  }
};

// One turn's input: what was typed, and what was put in with it.
struct PhAgentTurn {
  std::string message;
  std::vector<PhAgentAttachment> attachments;
};

// What a conversation can call: the engine's catalog, or none of it, and tools
// of its own -- what a graph node offers the agent it belongs to.
//
// Its own tools run on whatever thread the agent calls them from (the turn's
// worker, or the MCP server's HTTP thread for a CLI), never through the MCP
// dispatcher, so they must be safe to call from there. readOnly on one says it
// runs without asking, as it does for a catalog tool.
struct PhAgentTools {
  bool catalog = true;
  std::vector<PhToolCatalog::Tool> own;
};

// A tool the agent wants to run, as put to the user for approval.
struct PhAgentToolUse {
  std::string id;
  std::string name;
  nlohmann::json args;
};

// What PhAgentSession drives, made by PhChatModel::createAgent(): the
// engine's tool loop (PhApiAgent) or a plugin's own agent (a PhCliAgent).
// runTurn() blocks and belongs on a worker thread.
class PH_API PhAgentBackend {
public:
  using EventCallback = std::function<void(const PhAgentEvent &)>;
  // Asked before a tool that is not read-only runs; true allows it. May be
  // called on any thread and may block until the user decides.
  using ApprovalCallback = std::function<bool(const PhAgentToolUse &)>;

  virtual ~PhAgentBackend() = default;

  // The model it runs on, as set up now (its settings may have changed).
  virtual void setChatModel(std::shared_ptr<PhChatModel> model) = 0;
  virtual void setSystemPrompt(const std::string &prompt) = 0;
  // Whether it is someone else -- a graph's character -- rather than a CLI's
  // own coding assistant: the prompt is all it is told, and none of the
  // assistant's own tools, settings or project instructions come with it. An
  // agent without one ignores this.
  virtual void setReplacesBuiltInAgent(bool replaces) { (void)replaces; }
  // Unset runs every tool without asking.
  virtual void setApprovalCallback(ApprovalCallback callback) = 0;
  virtual void setTools(PhAgentTools tools) = 0;

  // Whether an attached file (a PDF) can go with a turn. When it cannot, the
  // caller says so rather than sending a message that quietly lost one.
  virtual bool acceptsDocuments() const { return false; }

  virtual void runTurn(const PhAgentTurn &turn,
                       const EventCallback &callback) = 0;
  // A turn that is only a message.
  void runTurn(const std::string &message, const EventCallback &callback) {
    runTurn(PhAgentTurn{message, {}}, callback);
  }
  // Any thread. Ends the running turn as soon as the backend can; runTurn
  // then returns without an Error.
  virtual void cancel() = 0;
  // Forget the conversation.
  virtual void reset() = 0;

  // What it takes to continue the conversation in a later process. Null when
  // the backend keeps no context worth restoring.
  virtual nlohmann::json saveState() const = 0;
  virtual void restoreState(const nlohmann::json &state) = 0;
};

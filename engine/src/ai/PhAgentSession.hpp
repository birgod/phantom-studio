#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhAiServer;
class PhToolCatalog;
class PhKnowledgeBase;

// One thing that happens during an agent turn, reported to the UI as it runs.
struct PhAgentEvent {
  // AssistantDelta is an incremental text chunk emitted while streaming; the UI
  // appends it to the current assistant message. AssistantText is a whole,
  // non-streamed message. Retrieval reports the knowledge-base hits injected
  // into the turn's context (RAG).
  enum class Type {
    AssistantText,
    AssistantDelta,
    Retrieval,
    ToolCall,
    ToolResult,
    Done,
    Error
  };
  Type type = Type::AssistantText;
  std::string text;          // AssistantText/Delta body / Error message
  std::string toolName;      // ToolCall / ToolResult
  nlohmann::json toolArgs;   // ToolCall
  nlohmann::json toolResult; // ToolResult result / Retrieval hits [{id,text,score}]
  bool toolError = false;    // ToolResult
};

// A conversational agent: holds history, runs the provider <-> tool ReAct loop
// against PhAiServer's provider and PhToolCatalog's tools. runTurn() blocks
// (does network + tool work) and must be called off the GUI thread; it reports
// progress through the callback so the UI can stream it. Headless-capable.
class PH_API PhAgentSession {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using EventCallback = std::function<void(const PhAgentEvent &)>;
  // Asked before a mutating tool runs; return true to allow, false to reject.
  // Called on the runTurn thread and may block until the user decides.
  using ApprovalCallback = std::function<bool(const std::string &toolName,
                                              const nlohmann::json &args)>;

  // True for tools that only read state and never need approval.
  static bool isReadOnlyTool(const std::string &toolName);

  PhAgentSession(PhAiServer &server, PhToolCatalog &catalog);
  ~PhAgentSession();

  PhAgentSession(const PhAgentSession &) = delete;
  PhAgentSession &operator=(const PhAgentSession &) = delete;

  void setProvider(const std::string &name); // empty = default provider
  void setModel(const std::string &model);
  void setSystemPrompt(const std::string &prompt);
  void setMaxIterations(int iterations);

  // Attach a retrieval knowledge base (RAG). When set, each turn embeds the
  // user message, retrieves the top-k nearest documents, and injects them into
  // the request context. Pass nullptr to disable. The knowledge base is not
  // owned; it must outlive the session.
  void setKnowledgeBase(PhKnowledgeBase *knowledge, size_t topK = 4);

  // Gate mutating tools behind user approval. Unset (default) runs all tools.
  void setApprovalCallback(ApprovalCallback callback);

  void clear(); // reset conversation history

  // Run one user turn: drive the tool-use loop to completion, invoking the
  // callback for each event (assistant text, tool calls/results, done/error).
  void runTurn(const std::string &userMessage, const EventCallback &callback);

  const std::vector<PhAiMessage> &history() const;
};

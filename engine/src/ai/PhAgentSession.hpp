#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhAiServer;
class PhToolCatalog;

// One thing that happens during an agent turn, reported to the UI as it runs.
struct PhAgentEvent {
  enum class Type { AssistantText, ToolCall, ToolResult, Done, Error };
  Type type = Type::AssistantText;
  std::string text;          // AssistantText body / Error message
  std::string toolName;      // ToolCall / ToolResult
  nlohmann::json toolArgs;   // ToolCall
  nlohmann::json toolResult; // ToolResult (handler return or error text)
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

  PhAgentSession(PhAiServer &server, PhToolCatalog &catalog);
  ~PhAgentSession();

  PhAgentSession(const PhAgentSession &) = delete;
  PhAgentSession &operator=(const PhAgentSession &) = delete;

  void setProvider(const std::string &name); // empty = default provider
  void setModel(const std::string &model);
  void setSystemPrompt(const std::string &prompt);
  void setMaxIterations(int iterations);

  void clear(); // reset conversation history

  // Run one user turn: drive the tool-use loop to completion, invoking the
  // callback for each event (assistant text, tool calls/results, done/error).
  void runTurn(const std::string &userMessage, const EventCallback &callback);

  const std::vector<PhAiMessage> &history() const;
};

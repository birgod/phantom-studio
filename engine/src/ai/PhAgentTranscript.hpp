#pragma once

#include "ai/PhAgentBackend.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// One row of a conversation as a person reads it. A tool call and its result
// are one entry: the result finishes the call it answers.
struct PhAgentEntry {
  enum class Kind { User, Assistant, Tool, Retrieval, Notice, Error };
  enum class ToolStatus { Running, Succeeded, Failed };

  Kind kind = Kind::Notice;
  std::string text;
  // User: what the editor attached ([{ id, name, type, scene }]).
  nlohmann::json context;
  // User: the files and assets put in with the message (never their bytes).
  nlohmann::json attachments;
  // Tool
  std::string toolId;
  std::string toolName;
  nlohmann::json toolArgs;
  nlohmann::json toolResult;
  ToolStatus toolStatus = ToolStatus::Running;
};

PH_API const char *phAgentEntryKindName(PhAgentEntry::Kind kind);

// The display record of a session. Backends report events; apply() is the
// only place they become entries.
class PH_API PhAgentTranscript {
public:
  const std::vector<PhAgentEntry> &entries() const { return _entries; }
  bool empty() const { return _entries.empty(); }

  size_t addUser(const std::string &text, const nlohmann::json &context,
                 const nlohmann::json &attachments = {});
  size_t addNotice(const std::string &text);

  // Returns the index of the entry the event created or changed, or -1 when
  // it changes nothing a person reads.
  int apply(const PhAgentEvent &event);

  // Ends the streamed assistant message, so the next delta starts a new one.
  // Tools still running when a turn ends never will: they are marked failed.
  // Returns the indices it changed.
  std::vector<size_t> endTurn();

  int contextTokens() const { return _contextTokens; }
  int outputTokens() const { return _outputTokens; }

  nlohmann::json toJson() const;
  static PhAgentTranscript fromJson(const nlohmann::json &json);

private:
  std::vector<PhAgentEntry> _entries;
  int _streaming = -1; // assistant entry receiving deltas
  int _contextTokens = 0;
  int _outputTokens = 0;
};

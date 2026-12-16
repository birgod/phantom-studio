#pragma once

#include "ai/PhConversationMemory.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <stop_token>
#include <string>

class PhDatabaseResource;

// Where a conversation is kept.
enum class PhConversationStoreKind {
  Memory,   // the engine's memory: gone when it stops
  File,     // a file per conversation in the project's .phantom folder
  Database, // a table of a Database asset
};

// A conversation an LLM or Agent node picks up and goes on with: wire
// `conversation` to its `conversation` (not `memory`: the Agent has a
// property of that name). The run of a workflow is new every time, so what
// was said before is kept here, under `key` -- one conversation per user, per
// chat, per order ({{user}} is the value of an input of that name).
//
// Only what was said is kept (the messages and the replies), so another model
// can go on with it; a run brings the last `keep` messages.
class PH_API PhConversationMemoryNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr const char *kLinkType = "chatMemory";

  PhConversationMemoryNode();
  ~PhConversationMemoryNode() override;

  const std::string &key() const;
  void setKey(const std::string &key);
  PhConversationStoreKind store() const;
  void setStore(PhConversationStoreKind store);
  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  const std::string &table() const;
  void setTable(const std::string &table);
  int keep() const;
  void setKeep(int messages);
  PhDiagnostic status() const;

  // Forgets the conversation under the key as it is now.
  void clear();

  // The conversation as the properties and pins are now; null with `error`
  // saying why. Graph thread; what it returns is used off it, and a database
  // waits no longer than `stop`.
  std::shared_ptr<PhConversationMemory> memory(std::string &error,
                                               std::stop_token stop) const;

  void process() override;
};

// The conversation wired into `node`'s `conversation`: null when none is (no
// error), or null with `error` saying why it cannot be used. Graph thread.
PH_API std::shared_ptr<PhConversationMemory>
phTakeConversation(const PhGraphNode &node, std::string &error,
                   std::stop_token stop = {});

// The conversations kept in the engine's memory.
PH_API std::shared_ptr<PhMemoryConversationStore> phMemoryConversations();

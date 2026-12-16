#pragma once

#include "ai/PhAiTypes.hpp"
#include "reflection/PhApi.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// Where conversations are kept between runs, by key: a workflow's run is new
// every time, so what was said before has to be somewhere else. Only what was
// said is kept -- the user's messages and the replies, in words -- not the
// tools called on the way, so any model can pick a conversation up. Any
// thread; a store that cannot be reached throws std::runtime_error.
class PH_API PhConversationStore {
public:
  virtual ~PhConversationStore() = default;

  // The last `count` messages kept under `key`, oldest first.
  virtual std::vector<PhAiMessage> load(const std::string &key,
                                        size_t count) = 0;
  // Adds `messages` after those under `key`. Two runs on one key at once both
  // keep what they said, neither overwrites the other.
  virtual void append(const std::string &key,
                      const std::vector<PhAiMessage> &messages) = 0;
  virtual void clear(const std::string &key) = 0;
};

// In the engine's memory: gone when it stops. Each key keeps its last
// `kMemoryLimit` messages.
class PH_API PhMemoryConversationStore : public PhConversationStore {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr size_t kMemoryLimit = 1000;

  PhMemoryConversationStore();
  ~PhMemoryConversationStore() override;

  std::vector<PhAiMessage> load(const std::string &key, size_t count) override;
  void append(const std::string &key,
              const std::vector<PhAiMessage> &messages) override;
  void clear(const std::string &key) override;
};

// A file per key in `folder` (the project's .phantom/conversations): kept
// across runs of this machine, not shared with the project.
class PH_API PhFileConversationStore : public PhConversationStore {
private:
  std::filesystem::path _folder;

public:
  explicit PhFileConversationStore(std::filesystem::path folder);

  std::filesystem::path fileOf(const std::string &key) const;
  std::vector<PhAiMessage> load(const std::string &key, size_t count) override;
  void append(const std::string &key,
              const std::vector<PhAiMessage> &messages) override;
  void clear(const std::string &key) override;
};

// One conversation as a node takes it for a run: where, which, and how much
// of it to bring.
struct PH_API PhConversationMemory {
  std::shared_ptr<PhConversationStore> store;
  std::string key;
  size_t keep = 20; // messages brought into a run

  std::vector<PhAiMessage> load() const { return store->load(key, keep); }
  // What one run said: the message and the reply.
  void add(const std::string &message, const std::string &reply) const;
};

// The conversation as text, for a model that is told it rather than given it
// as its own history (a CLI agent); empty when there is none.
PH_API std::string phConversationText(const std::vector<PhAiMessage> &messages);

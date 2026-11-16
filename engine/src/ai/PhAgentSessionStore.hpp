#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class PhAgentSession;

struct PhAgentSessionInfo {
  std::string id;
  std::string title;
  int64_t updatedAt = 0; // unix milliseconds
};

// Sessions on disk, one JSON file each. What was said with this project on
// this machine: never committed, so it lives under .phantom/ like
// PhEditorSession.
class PH_API PhAgentSessionStore {
public:
  explicit PhAgentSessionStore(std::filesystem::path directory);

  // <project>/.phantom/agent/sessions
  static std::filesystem::path projectDirectory();

  const std::filesystem::path &directory() const { return _directory; }

  std::vector<PhAgentSessionInfo> list() const; // newest first
  std::unique_ptr<PhAgentSession> load(const std::string &id) const;
  bool save(const PhAgentSession &session) const;
  bool remove(const std::string &id) const;

private:
  std::filesystem::path pathFor(const std::string &id) const;

  std::filesystem::path _directory;
};

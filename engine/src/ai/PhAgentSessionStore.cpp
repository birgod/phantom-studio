#include "ai/PhAgentSessionStore.hpp"

#include "ai/PhAgentSession.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace {
PhArchive readJson(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  const std::string text{std::istreambuf_iterator<char>(in),
                         std::istreambuf_iterator<char>()};
  return PhArchive::fromJson(text);
}
} // namespace

PhAgentSessionStore::PhAgentSessionStore(fs::path directory)
    : _directory(std::move(directory)) {}

fs::path PhAgentSessionStore::projectDirectory() {
  return PhFilePath::projectRoot() / ".phantom" / "agent" / "sessions";
}

fs::path PhAgentSessionStore::pathFor(const std::string &id) const {
  // Ids name files; one that could climb out of the directory names none.
  if (id.empty() || id.find_first_of("/\\.") != std::string::npos)
    return {};
  return _directory / (id + ".json");
}

std::vector<PhAgentSessionInfo> PhAgentSessionStore::list() const {
  std::vector<PhAgentSessionInfo> sessions;
  std::error_code ec;
  for (const auto &file : fs::directory_iterator(_directory, ec)) {
    if (file.path().extension() != ".json")
      continue;
    const PhArchive json = readJson(file.path());
    if (!json.isObject())
      continue;
    sessions.push_back({json.value("id", file.path().stem().string()),
                        json.value("title", std::string()),
                        json.value("updatedAt", int64_t{0})});
  }
  std::ranges::sort(sessions, std::greater{}, &PhAgentSessionInfo::updatedAt);
  return sessions;
}

std::unique_ptr<PhAgentSession>
PhAgentSessionStore::load(const std::string &id) const {
  const fs::path path = pathFor(id);
  if (path.empty())
    return nullptr;
  const PhArchive json = readJson(path);
  return json.isObject() ? PhAgentSession::fromJson(json) : nullptr;
}

bool PhAgentSessionStore::save(const PhAgentSession &session) const {
  const fs::path path = pathFor(session.id());
  if (path.empty())
    return false;
  std::error_code ec;
  fs::create_directories(_directory, ec);
  // Write aside and rename, so a crash mid-write never loses the session.
  const fs::path temporary = fs::path(path).concat(".tmp");
  {
    std::ofstream out(temporary, std::ios::trunc);
    if (!out)
      return false;
    out << session.toJson().toJson(1);
    if (!out)
      return false;
  }
  fs::rename(temporary, path, ec);
  return !ec;
}

bool PhAgentSessionStore::remove(const std::string &id) const {
  const fs::path path = pathFor(id);
  std::error_code ec;
  return !path.empty() && fs::remove(path, ec);
}

#include "ai/PhConversationMemory.hpp"

#include "os/PhAtomicFile.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace {
using Json = PhArchive;

// Only what was said: who said it and the words.
Json said(const PhAiMessage &message) {
  return Json::object({{"role", phAiRoleName(message.role)},
                       {"content", message.content}});
}

PhAiMessage saidFrom(const std::string &role, const std::string &content) {
  PhAiMessage message;
  message.role = phAiRoleFromName(role);
  message.content = content;
  return message;
}

// Folders are shared by every key: one lock is enough for files this small.
std::mutex &filesMutex() {
  static std::mutex mutex;
  return mutex;
}

std::vector<PhAiMessage> readFile(const std::filesystem::path &file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return {};
  std::stringstream text;
  text << in.rdbuf();
  std::vector<PhAiMessage> messages;
  const Json kept = Json::fromJson(text.str());
  for (const auto &message : kept["messages"].elements())
    messages.push_back(saidFrom(message.value("role", "user"),
                                message.value("content", "")));
  return messages;
}

} // namespace

struct PhMemoryConversationStore::Impl {
  std::mutex mutex;
  std::map<std::string, std::deque<PhAiMessage>> conversations;
};

PhMemoryConversationStore::PhMemoryConversationStore()
    : _impl(std::make_unique<Impl>()) {}
PhMemoryConversationStore::~PhMemoryConversationStore() = default;

std::vector<PhAiMessage>
PhMemoryConversationStore::load(const std::string &key, size_t count) {
  std::lock_guard lock(_impl->mutex);
  const auto found = _impl->conversations.find(key);
  if (found == _impl->conversations.end())
    return {};
  const auto &kept = found->second;
  const size_t from = kept.size() > count ? kept.size() - count : 0;
  return {kept.begin() + static_cast<std::ptrdiff_t>(from), kept.end()};
}

void PhMemoryConversationStore::append(
    const std::string &key, const std::vector<PhAiMessage> &messages) {
  std::lock_guard lock(_impl->mutex);
  auto &kept = _impl->conversations[key];
  for (const auto &message : messages)
    kept.push_back(saidFrom(phAiRoleName(message.role), message.content));
  while (kept.size() > kMemoryLimit)
    kept.pop_front();
}

void PhMemoryConversationStore::clear(const std::string &key) {
  std::lock_guard lock(_impl->mutex);
  _impl->conversations.erase(key);
}

PhFileConversationStore::PhFileConversationStore(std::filesystem::path folder)
    : _folder(std::move(folder)) {}

std::filesystem::path
PhFileConversationStore::fileOf(const std::string &key) const {
  // Readable where the key is, and still one file per key when two keys
  // read the same once cleaned.
  std::string name;
  for (const char c : key)
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')
      if (name.size() < 48)
        name += c;
  uint64_t hash = 1469598103934665603ull;
  for (const char c : key)
    hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
  return _folder / std::format("{}{}{:016x}.json", name,
                               name.empty() ? "" : "-", hash);
}

std::vector<PhAiMessage> PhFileConversationStore::load(const std::string &key,
                                                       size_t count) {
  std::lock_guard lock(filesMutex());
  auto messages = readFile(fileOf(key));
  if (messages.size() > count)
    messages.erase(messages.begin(),
                   messages.end() - static_cast<std::ptrdiff_t>(count));
  return messages;
}

void PhFileConversationStore::append(const std::string &key,
                                     const std::vector<PhAiMessage> &messages) {
  std::lock_guard lock(filesMutex());
  const auto file = fileOf(key);
  auto kept = readFile(file);
  kept.insert(kept.end(), messages.begin(), messages.end());
  if (kept.size() > PhMemoryConversationStore::kMemoryLimit)
    kept.erase(kept.begin(),
               kept.end() - static_cast<std::ptrdiff_t>(
                                PhMemoryConversationStore::kMemoryLimit));
  Json document = Json::object({{"key", key}, {"messages", Json::array()}});
  for (const auto &message : kept)
    document["messages"].push(said(message));
  std::error_code error;
  std::filesystem::create_directories(_folder, error);
  if (!phWriteFileAtomically(file.string(), document.toJson(2), true))
    throw std::runtime_error("could not write " + file.string());
}

void PhFileConversationStore::clear(const std::string &key) {
  std::lock_guard lock(filesMutex());
  std::error_code error;
  std::filesystem::remove(fileOf(key), error);
}

void PhConversationMemory::add(const std::string &message,
                               const std::string &reply) const {
  store->append(key, {{PhAiRole::User, message}, {PhAiRole::Assistant, reply}});
}

std::string phConversationText(const std::vector<PhAiMessage> &messages) {
  std::string text;
  for (const auto &message : messages) {
    if (message.role != PhAiRole::User && message.role != PhAiRole::Assistant)
      continue;
    text += message.role == PhAiRole::User ? "User: " : "You: ";
    text += message.content + "\n";
  }
  return text;
}

#include "PhConsoleSession.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"
#include "PhScriptTypes.hpp"
#include "PhScriptingServer.hpp"

struct PhConsoleSession::Impl {
  std::string language = "python";
  std::string prompt = ">>> ";
  std::vector<PhConsoleEntry> entries;
  size_t maxEntries = 200;
  uint64_t nextSequence = 1;
  PhScriptingServer *scriptingServer = nullptr;

  PhScriptingServer *resolveScriptingServer() const {
    if (scriptingServer)
      return scriptingServer;
    return PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  }

  PhConsoleEntry submit(const std::string &code,
                        const PhScriptContext *context) {
    PhConsoleEntry entry;
    entry.sequence = nextSequence++;
    entry.language = language;
    entry.input = code;

    if (auto *server = resolveScriptingServer()) {
      const PhScriptResult result =
          context ? server->runStringWithContext(code, language, *context)
                  : server->runString(code, language);
      entry.success = result.success;
      entry.value = result.value;
      entry.output = result.output;
      entry.error = result.error;
      entry.diagnostic = result.diagnostic;
    } else {
      entry.success = false;
      entry.diagnostic = "PhScriptingServer is not available";
    }

    entries.push_back(entry);
    if (entries.size() > maxEntries) {
      const auto removeCount = entries.size() - maxEntries;
      entries.erase(entries.begin(),
                    entries.begin() + static_cast<std::ptrdiff_t>(removeCount));
    }
    return entry;
  }
};

PhConsoleSession::PhConsoleSession() : _impl(std::make_unique<Impl>()) {}

PhConsoleSession::~PhConsoleSession() = default;

const std::string &PhConsoleSession::language() const {
  return _impl->language;
}

void PhConsoleSession::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhConsoleSession::prompt() const { return _impl->prompt; }

void PhConsoleSession::setPrompt(const std::string &prompt) {
  if (_impl->prompt == prompt)
    return;
  _impl->prompt = prompt;
  notifyPropertyChanged("prompt");
}

size_t PhConsoleSession::maxEntries() const { return _impl->maxEntries; }

void PhConsoleSession::setMaxEntries(size_t maxEntries) {
  if (_impl->maxEntries == maxEntries)
    return;

  _impl->maxEntries = maxEntries;
  if (_impl->entries.size() > _impl->maxEntries) {
    const auto removeCount = _impl->entries.size() - _impl->maxEntries;
    _impl->entries.erase(_impl->entries.begin(),
                         _impl->entries.begin() +
                             static_cast<std::ptrdiff_t>(removeCount));
    notifyPropertyChanged("entries");
  }
  notifyPropertyChanged("maxEntries");
}

void PhConsoleSession::setScriptingServer(PhScriptingServer *server) {
  _impl->scriptingServer = server;
}

PhConsoleEntry PhConsoleSession::submit(const std::string &code) {
  PhConsoleEntry entry = _impl->submit(code, nullptr);
  notifyPropertyChanged("entries");
  return entry;
}

PhConsoleEntry
PhConsoleSession::submitWithContext(const std::string &code,
                                    const PhScriptContext &context) {
  PhConsoleEntry entry = _impl->submit(code, &context);
  notifyPropertyChanged("entries");
  return entry;
}

PhScriptCompletionResult PhConsoleSession::complete(const std::string &code,
                                                    int64_t cursor) const {
  if (auto *server = _impl->resolveScriptingServer())
    return server->complete(code, _impl->language, cursor);
  return PhScriptCompletionResult::fail("PhScriptingServer is not available");
}

void PhConsoleSession::clear() {
  if (_impl->entries.empty())
    return;
  _impl->entries.clear();
  notifyPropertyChanged("entries");
}

std::vector<PhConsoleEntry> PhConsoleSession::entries() const {
  return _impl->entries;
}

PhConsoleEntry PhConsoleSession::lastEntry() const {
  if (_impl->entries.empty())
    return {};
  return _impl->entries.back();
}

PhConsoleSnapshot PhConsoleSession::snapshot() const {
  PhConsoleSnapshot snapshot;
  snapshot.entries = _impl->entries;
  snapshot.nextSequence = _impl->nextSequence;
  return snapshot;
}

PH_REGISTRATION {
  PhType<PhConsoleSession>("PhConsoleSession")
      .constructor<>()
      .base_class<PhObject>()
      .property("language", &PhConsoleSession::language,
                &PhConsoleSession::setLanguage)
      .property("prompt", &PhConsoleSession::prompt,
                &PhConsoleSession::setPrompt)
      .property("maxEntries", &PhConsoleSession::maxEntries,
                &PhConsoleSession::setMaxEntries)
      .readonly_property("entries", &PhConsoleSession::entries)
      .method("submit", &PhConsoleSession::submit)
      .parameter_names({"code"})
      .method("submitWithContext", &PhConsoleSession::submitWithContext)
      .parameter_names({"code", "context"})
      .method("complete", &PhConsoleSession::complete)
      .parameter_names({"code", "cursor"})
      .defaults({-1})
      .method("clear", &PhConsoleSession::clear)
      .method("lastEntry", &PhConsoleSession::lastEntry)
      .method("snapshot", &PhConsoleSession::snapshot);
}

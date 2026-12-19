#include "scripting/PhConsoleSession.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptTypes.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <atomic>
#include <cstdint>
#include <utility>

namespace {

PhScriptContext scopedConsoleContext(const std::string &sessionId,
                                     uint64_t serial,
                                     const PhScriptContext *context = nullptr) {
  PhScriptContext result;
  if (context)
    result = *context;
  result.setValue(PhScriptContext::ScopeName,
                  "console:" + sessionId + ":" + std::to_string(serial));
  return result;
}
} // namespace

struct PhConsoleSession::Impl {
  // Tells its scope from that of an earlier session of the same id.
  static inline std::atomic<uint64_t> nextSerial{1};
  const uint64_t serial = nextSerial.fetch_add(1, std::memory_order_relaxed);
  std::string language = "python";
  std::string prompt = ">>> ";
  std::string prelude;
  bool preludeApplied = false;
  std::string preludeAppliedLanguage;
  std::vector<PhConsoleEntry> entries;
  size_t maxEntries = 200;
  uint64_t nextSequence = 1;
  PhScriptingServer *scriptingServer = nullptr;

  PhConsoleEntry appendEntry(PhConsoleEntry entry) {
    entries.push_back(std::move(entry));
    if (entries.size() > maxEntries) {
      const auto removeCount = entries.size() - maxEntries;
      entries.erase(entries.begin(),
                    entries.begin() + static_cast<std::ptrdiff_t>(removeCount));
    }
    return entries.back();
  }

  PhScriptingServer *resolveScriptingServer() const {
    if (scriptingServer)
      return scriptingServer;
    return PhEngine::instance().findSubsystem<PhScriptingServer>();
  }

  std::string effectivePrelude() const {
    if (!prelude.empty())
      return prelude;
    if (language == "python")
      return "import PhantomEngine\n";
    return {};
  }

  PhScriptResult ensurePrelude(const PhScriptContext &context) {
    const std::string code = effectivePrelude();
    if (code.empty())
      return PhScriptResult::ok();
    if (preludeApplied && preludeAppliedLanguage == language)
      return PhScriptResult::ok();

    auto *server = resolveScriptingServer();
    if (!server)
      return PhScriptResult::fail("PhScriptingServer is not available");

    PhScriptResult result =
        server->runStringWithContext(code, language, context);
    if (result.success) {
      preludeApplied = true;
      preludeAppliedLanguage = language;
    }
    return result;
  }

  PhConsoleEntry submit(const std::string &code,
                        const PhScriptContext *context) {
    PhConsoleEntry entry;
    entry.sequence = nextSequence++;
    entry.language = language;
    entry.input = code;

    if (auto *server = resolveScriptingServer()) {
      PhScriptContext emptyContext;
      const PhScriptContext &runContext = context ? *context : emptyContext;
      PhScriptResult preludeResult = ensurePrelude(runContext);
      if (!preludeResult.success) {
        entry.success = false;
        entry.output = preludeResult.output;
        entry.error = preludeResult.error;
        entry.diagnostic =
            "Console prelude failed: " + preludeResult.diagnostic;
        return appendEntry(std::move(entry));
      }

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

    return appendEntry(std::move(entry));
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
  _impl->preludeApplied = false;
  _impl->preludeAppliedLanguage.clear();
  notifyPropertyChanged("language");
}

const std::string &PhConsoleSession::prompt() const { return _impl->prompt; }

void PhConsoleSession::setPrompt(const std::string &prompt) {
  if (_impl->prompt == prompt)
    return;
  _impl->prompt = prompt;
  notifyPropertyChanged("prompt");
}

const std::string &PhConsoleSession::prelude() const { return _impl->prelude; }

void PhConsoleSession::setPrelude(const std::string &prelude) {
  if (_impl->prelude == prelude)
    return;
  _impl->prelude = prelude;
  _impl->preludeApplied = false;
  _impl->preludeAppliedLanguage.clear();
  notifyPropertyChanged("prelude");
}

PhScriptResult PhConsoleSession::runPrelude() {
  PhScriptContext context = scopedConsoleContext(id(), _impl->serial);
  PhScriptResult result = _impl->ensurePrelude(context);
  if (!result.success)
    return result;
  notifyPropertyChanged("prelude");
  return result;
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
  PhScriptContext context = scopedConsoleContext(id(), _impl->serial);
  PhConsoleEntry entry = _impl->submit(code, &context);
  notifyPropertyChanged("entries");
  return entry;
}

PhConsoleEntry
PhConsoleSession::submitWithContext(const std::string &code,
                                    const PhScriptContext &context) {
  PhScriptContext scopedContext =
      scopedConsoleContext(id(), _impl->serial, &context);
  PhConsoleEntry entry = _impl->submit(code, &scopedContext);
  notifyPropertyChanged("entries");
  return entry;
}

PhScriptCompletionResult PhConsoleSession::complete(const std::string &code,
                                                    int64_t cursor) const {
  PhScriptContext context = scopedConsoleContext(id(), _impl->serial);
  PhScriptResult preludeResult = _impl->ensurePrelude(context);
  if (!preludeResult.success)
    return PhScriptCompletionResult::fail("Console prelude failed: " +
                                          preludeResult.diagnostic);

  if (auto *server = _impl->resolveScriptingServer())
    return server->completeWithContext(code, _impl->language, cursor, context);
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
  PhType<PhConsoleSession>("ConsoleSession")
      .module("Scripting")
      .constructor<>()
      .base_class<PhObject>()
      .property("language", &PhConsoleSession::language,
                &PhConsoleSession::setLanguage)
      .property("prompt", &PhConsoleSession::prompt,
                &PhConsoleSession::setPrompt)
      .property("prelude", &PhConsoleSession::prelude,
                &PhConsoleSession::setPrelude)
      .property("maxEntries", &PhConsoleSession::maxEntries,
                &PhConsoleSession::setMaxEntries)
      .readonly_property("entries", &PhConsoleSession::entries)
      .method("submit", &PhConsoleSession::submit)
      .params({"code"})
      .method("submitWithContext", &PhConsoleSession::submitWithContext)
      .params({"code", "context"})
      .method("complete", &PhConsoleSession::complete)
      .params({"code", "cursor"})
      .defaults({-1})
      .method("runPrelude", &PhConsoleSession::runPrelude)
      .method("clear", &PhConsoleSession::clear)
      .method("lastEntry", &PhConsoleSession::lastEntry)
      .method("snapshot", &PhConsoleSession::snapshot);
}

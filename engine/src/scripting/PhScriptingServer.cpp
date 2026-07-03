#include "PhScriptingServer.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include "PhScriptingLanguage.hpp"
#include <filesystem>
#include <unordered_map>

struct PhScriptingServer::Impl {
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      languageBackends;
  bool initialized = false;

  std::string getLanguageForExtension(const std::string &extension) const;
  void cleanExpiredBackends();
};

PhScriptingServer::PhScriptingServer() : _impl(std::make_unique<Impl>()) {}

PhScriptingServer::~PhScriptingServer() = default;

bool PhScriptingServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhScriptingServer::finalize() {
  if (!_impl->initialized)
    return;
  _impl->languageBackends.clear();
  _impl->initialized = false;
}

void PhScriptingServer::registerLanguage(
    const std::shared_ptr<PhScriptingLanguage> &backend) {
  if (!backend)
    return;

  const std::string &name = backend->getName();
  if (_impl->languageBackends.contains(name))
    return;

  _impl->languageBackends[name] = backend;
}

void PhScriptingServer::unregisterLanguage(const std::string &languageName) {
  _impl->languageBackends.erase(languageName);
}

PhScriptResult PhScriptingServer::runString(const std::string &code,
                                            const std::string &languageName) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runString(code);
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

PhScriptResult
PhScriptingServer::runStringWithContext(const std::string &code,
                                        const std::string &languageName,
                                        const PhScriptContext &context) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runStringWithContext(code, context);
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

PhScriptCompletionResult
PhScriptingServer::complete(const std::string &code,
                            const std::string &languageName, int64_t cursor) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptCompletionResult::fail(
        "Scripting language not registered: " + languageName);

  if (auto backend = it->second.lock()) {
    return backend->complete(code, cursor);
  }
  _impl->languageBackends.erase(it);
  return PhScriptCompletionResult::fail("Scripting language expired: " +
                                        languageName);
}

void PhScriptingServer::executeString(const std::string &code,
                                      const std::string &languageName) {
  (void)runString(code, languageName);
}

PhScriptResult PhScriptingServer::runFile(const std::string &path) {
  namespace fs = std::filesystem;

  const fs::path resolvedPath = PhFilePath::resolve(path);
  if (!fs::exists(resolvedPath))
    return PhScriptResult::fail("Script file not found: " + path);

  std::string extension = PhFilePath::toUtf8(resolvedPath.extension());
  std::string languageName = _impl->getLanguageForExtension(extension);

  if (languageName.empty())
    return PhScriptResult::fail("No scripting language for extension: " +
                                extension);

  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptResult::fail("Scripting language not registered: " +
                                languageName);

  if (auto backend = it->second.lock()) {
    return backend->runFile(PhFilePath::toUtf8(resolvedPath));
  }
  _impl->languageBackends.erase(it);
  return PhScriptResult::fail("Scripting language expired: " + languageName);
}

void PhScriptingServer::executeFile(const std::string &path) {
  (void)runFile(path);
}

bool PhScriptingServer::hasLanguage(const std::string &languageName) const {
  auto it = _impl->languageBackends.find(languageName);
  return it != _impl->languageBackends.end() && !it->second.expired();
}

std::vector<std::string> PhScriptingServer::getRegisteredLanguages() const {
  std::vector<std::string> languages;
  for (auto it = _impl->languageBackends.begin();
       it != _impl->languageBackends.end();) {
    if (!it->second.expired()) {
      languages.push_back(it->first);
      ++it;
    } else {
      it = _impl->languageBackends.erase(it);
    }
  }
  return languages;
}

std::string PhScriptingServer::Impl::getLanguageForExtension(
    const std::string &extension) const {
  static const std::unordered_map<std::string, std::string> extensionMap = {
      {".py", "python"},      {".pyw", "python"},
      {".js", "javascript"},  {".mjs", "javascript"},
      {".lua", "lua"},        {".rb", "ruby"},
      {".pl", "perl"},        {".sh", "bash"},
      {".ps1", "powershell"}, {".r", "r"},
      {".jl", "julia"},
  };

  auto it = extensionMap.find(extension);
  return (it != extensionMap.end()) ? it->second : "";
}

void PhScriptingServer::Impl::cleanExpiredBackends() {
  for (auto it = languageBackends.begin(); it != languageBackends.end();) {
    if (it->second.expired()) {
      it = languageBackends.erase(it);
    } else {
      ++it;
    }
  }
}

PH_REGISTRATION {
  PhType<PhScriptingServer>("PhScriptingServer")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhScriptingServer::initialize)
      .method("finalize", &PhScriptingServer::finalize)
      .method("registerLanguage", &PhScriptingServer::registerLanguage)
      .parameter_names({"backend"})
      .method("unregisterLanguage", &PhScriptingServer::unregisterLanguage)
      .parameter_names({"languageName"})
      .method("runString", &PhScriptingServer::runString)
      .parameter_names({"code", "languageName"})
      .method("runStringWithContext", &PhScriptingServer::runStringWithContext)
      .parameter_names({"code", "languageName", "context"})
      .method("runFile", &PhScriptingServer::runFile)
      .parameter_names({"path"})
      .method("complete", &PhScriptingServer::complete)
      .parameter_names({"code", "languageName", "cursor"})
      .defaults({-1})
      .method("executeString", &PhScriptingServer::executeString)
      .parameter_names({"code", "languageName"})
      .method("executeFile", &PhScriptingServer::executeFile)
      .parameter_names({"path"})
      .method("hasLanguage", &PhScriptingServer::hasLanguage)
      .parameter_names({"languageName"})
      .method("getRegisteredLanguages",
              &PhScriptingServer::getRegisteredLanguages);
}

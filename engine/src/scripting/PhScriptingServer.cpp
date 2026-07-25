#include "PhScriptingServer.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include "PhScriptingLanguage.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_map>

namespace {
std::string normalizeExtension(std::string extension) {
  if (extension.empty())
    return {};
  if (extension.front() != '.')
    extension.insert(extension.begin(), '.');
  std::ranges::transform(extension, extension.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return extension;
}
} // namespace

struct PhScriptingServer::Impl {
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      languageBackends;
  bool initialized = false;

  std::string getLanguageForExtension(const std::string &extension) const;
  std::vector<PhScriptLanguageInfo> getRegisteredLanguageInfos() const;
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
  return completeWithContext(code, languageName, cursor, {});
}

PhScriptCompletionResult PhScriptingServer::completeWithContext(
    const std::string &code, const std::string &languageName, int64_t cursor,
    const PhScriptContext &context) {
  auto it = _impl->languageBackends.find(languageName);
  if (it == _impl->languageBackends.end())
    return PhScriptCompletionResult::fail(
        "Scripting language not registered: " + languageName);

  if (auto backend = it->second.lock()) {
    return backend->completeWithContext(code, cursor, context);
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

  const std::string extension = PhFilePath::toUtf8(resolvedPath.extension());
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

std::string
PhScriptingServer::getLanguageForExtension(const std::string &extension) const {
  return _impl->getLanguageForExtension(extension);
}

std::string
PhScriptingServer::getLanguageForPath(const std::string &path) const {
  const std::filesystem::path scriptPath(path);
  return getLanguageForExtension(PhFilePath::toUtf8(scriptPath.extension()));
}

std::vector<std::string> PhScriptingServer::getRegisteredLanguages() const {
  std::vector<std::string> languages;
  for (const PhScriptLanguageInfo &info : getRegisteredLanguageInfos())
    languages.push_back(info.name);
  return languages;
}

std::vector<PhScriptLanguageInfo>
PhScriptingServer::getRegisteredLanguageInfos() const {
  return _impl->getRegisteredLanguageInfos();
}

std::string PhScriptingServer::Impl::getLanguageForExtension(
    const std::string &extension) const {
  const std::string normalizedExtension = normalizeExtension(extension);
  for (const auto &[name, backend] : languageBackends) {
    if (auto locked = backend.lock()) {
      if (normalizeExtension(locked->getExtension()) == normalizedExtension)
        return name;
    }
  }

  static const std::unordered_map<std::string, std::string> extensionMap = {
      {".py", "python"},      {".pyw", "python"},
      {".js", "javascript"},  {".mjs", "javascript"},
      {".lua", "lua"},        {".rb", "ruby"},
      {".pl", "perl"},        {".sh", "bash"},
      {".ps1", "powershell"}, {".r", "r"},
      {".jl", "julia"},
  };

  auto it = extensionMap.find(normalizedExtension);
  return (it != extensionMap.end()) ? it->second : "";
}

std::vector<PhScriptLanguageInfo>
PhScriptingServer::Impl::getRegisteredLanguageInfos() const {
  std::vector<PhScriptLanguageInfo> languages;
  languages.reserve(languageBackends.size());
  for (const auto &[name, backend] : languageBackends) {
    if (auto locked = backend.lock())
      languages.push_back({name, locked->getExtension()});
  }
  std::sort(languages.begin(), languages.end(),
            [](const PhScriptLanguageInfo &a, const PhScriptLanguageInfo &b) {
              return a.name < b.name;
            });
  return languages;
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
      .module("Phantom.Scripting")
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
      .method("completeWithContext", &PhScriptingServer::completeWithContext)
      .parameter_names({"code", "languageName", "cursor", "context"})
      .method("executeString", &PhScriptingServer::executeString)
      .parameter_names({"code", "languageName"})
      .method("executeFile", &PhScriptingServer::executeFile)
      .parameter_names({"path"})
      .method("hasLanguage", &PhScriptingServer::hasLanguage)
      .parameter_names({"languageName"})
      .method("getLanguageForExtension",
              &PhScriptingServer::getLanguageForExtension)
      .parameter_names({"extension"})
      .method("getLanguageForPath", &PhScriptingServer::getLanguageForPath)
      .parameter_names({"path"})
      .method("getRegisteredLanguages",
              &PhScriptingServer::getRegisteredLanguages)
      .method("getRegisteredLanguageInfos",
              &PhScriptingServer::getRegisteredLanguageInfos);
}

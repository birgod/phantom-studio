#include "PhScriptingServer.hpp"
#include "PhReflection.hpp"
#include "PhScriptingLanguage.hpp"
#include <filesystem>
#include <iostream>
#include <unordered_map>

struct PhScriptingServer::Impl {
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      languageBackends;
  bool initialized = false;

  // Helper methods
  std::string getLanguageForExtension(const std::string &extension) const;
  void cleanExpiredBackends();
};

// --- Constructor & Destructor ---
PhScriptingServer::PhScriptingServer() : _impl(std::make_unique<Impl>()) {}

PhScriptingServer::~PhScriptingServer() = default;

// --- Interface Implementation ---
bool PhScriptingServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "[PhScriptingServer] Already initialized" << std::endl;
    return false;
  }

  std::cout << "[PhScriptingServer] Initialized" << std::endl;
  _impl->initialized = true;
  return true;
}

void PhScriptingServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "[PhScriptingServer] Finalizing..." << std::endl;
  _impl->languageBackends.clear();
  _impl->initialized = false;
}

// --- Language Management ---
void PhScriptingServer::registerLanguage(
    const std::shared_ptr<PhScriptingLanguage> &backend) {
  if (!backend) {
    std::cerr << "[PhScriptingServer] Cannot register null backend"
              << std::endl;
    return;
  }

  const std::string &name = backend->getName();
  if (_impl->languageBackends.count(name)) {
    std::cerr << "[PhScriptingServer] Language '" << name
              << "' is already registered" << std::endl;
    return;
  }

  std::cout << "[PhScriptingServer] Registering language: " << name
            << std::endl;
  _impl->languageBackends[name] = backend;
}

void PhScriptingServer::unregisterLanguage(const std::string &languageName) {
  auto it = _impl->languageBackends.find(languageName);
  if (it != _impl->languageBackends.end()) {
    std::cout << "[PhScriptingServer] Unregistering language: " << languageName
              << std::endl;
    _impl->languageBackends.erase(it);
  }
}

// --- Script Execution ---
void PhScriptingServer::executeString(const std::string &code,
                                      const std::string &languageName) {
  auto it = _impl->languageBackends.find(languageName);
  if (it != _impl->languageBackends.end()) {
    if (auto backend = it->second.lock()) {
      backend->executeString(code);
    } else {
      std::cerr << "[PhScriptingServer] Backend '" << languageName
                << "' has expired and will be removed" << std::endl;
      _impl->languageBackends.erase(it);
    }
  } else {
    std::cerr << "[PhScriptingServer] Language '" << languageName
              << "' not found" << std::endl;
  }
}

void PhScriptingServer::executeFile(const std::string &path) {
  namespace fs = std::filesystem;

  if (!fs::exists(path)) {
    std::cerr << "[PhScriptingServer] File not found: " << path << std::endl;
    return;
  }

  fs::path fs_path(path);
  std::string extension = fs_path.extension().string();
  std::string languageName = _impl->getLanguageForExtension(extension);

  if (languageName.empty()) {
    std::cerr << "[PhScriptingServer] Unknown file extension: " << extension
              << std::endl;
    return;
  }

  auto it = _impl->languageBackends.find(languageName);
  if (it != _impl->languageBackends.end()) {
    if (auto backend = it->second.lock()) {
      backend->executeFile(path);
    } else {
      std::cerr << "[PhScriptingServer] Backend '" << languageName
                << "' has expired" << std::endl;
      _impl->languageBackends.erase(it);
    }
  } else {
    std::cerr << "[PhScriptingServer] No backend for language '" << languageName
              << "'" << std::endl;
  }
}

// --- Query Methods ---
bool PhScriptingServer::hasLanguage(const std::string &languageName) const {
  auto it = _impl->languageBackends.find(languageName);
  if (it != _impl->languageBackends.end()) {
    return !it->second.expired();
  }
  return false;
}

/*std::vector<std::string> PhScriptingServer::getRegisteredLanguages() const {
  std::vector<std::string> languages;
  for (auto it = _impl->languageBackends.begin();
       it != _impl->languageBackends.end();) {
    if (!it->second.expired()) {
      languages.push_back(it->first);
      ++it;
    } else {
      // Clean up expired backends
      it = _impl->languageBackends.erase(it);
    }
  }
  return languages;
}*/

// --- Helper Methods Implementation ---
std::string PhScriptingServer::Impl::getLanguageForExtension(
    const std::string &extension) const {
  // Extension to language mapping
  static const std::unordered_map<std::string, std::string> extensionMap = {
      {".py", "python"},      {".pyw", "python"},
      {".js", "javascript"},  {".mjs", "javascript"},
      {".lua", "lua"},        {".rb", "ruby"},
      {".pl", "perl"},        {".sh", "bash"},
      {".ps1", "powershell"}, {".r", "r"},
      {".jl", "julia"},
      // Add more mappings as needed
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

// --- Registration ---
PH_REGISTRATION {
  PhType<PhScriptingServer>("PhScriptingServer")
      .constructor<>()
      .base_class<PhServerInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhScriptingServer::initialize)
      .method("finalize", &PhScriptingServer::finalize)
      .method("registerLanguage", &PhScriptingServer::registerLanguage)
      .method("unregisterLanguage", &PhScriptingServer::unregisterLanguage)
      .method("executeString", &PhScriptingServer::executeString)
      .method("executeFile", &PhScriptingServer::executeFile)
      .method("hasLanguage", &PhScriptingServer::hasLanguage);
  /*      .method("getRegisteredLanguages",
                &PhScriptingServer::getRegisteredLanguages);*/
}

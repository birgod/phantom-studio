#include "PhScriptingServer.hpp"
#include "PhReflection.hpp"
#include <filesystem>
#include <iostream>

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
}

bool PhScriptingServer::initialize() {
  std::cout << "[PhScriptingServer] Initialized" << std::endl;
  return true;
}

void PhScriptingServer::finalize() {
  std::cout << "[PhScriptingServer] Finalizing..." << std::endl;
  _languageBackends.clear();
}

void PhScriptingServer::registerLanguage(
    const std::shared_ptr<PhScriptingLanguage> &backend) {
  if (!backend) {
    std::cerr << "[PhScriptingServer] Cannot register null backend"
              << std::endl;
    return;
  }

  const std::string &name = backend->getName();
  if (_languageBackends.count(name)) {
    std::cerr << "[PhScriptingServer] Language '" << name
              << "' is already registered" << std::endl;
    return;
  }

  std::cout << "[PhScriptingServer] Registering language: " << name
            << std::endl;
  _languageBackends[name] = backend;
}

void PhScriptingServer::unregisterLanguage(const std::string &languageName) {
  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    std::cout << "[PhScriptingServer] Unregistering language: " << languageName
              << std::endl;
    _languageBackends.erase(it);
  }
}

void PhScriptingServer::executeString(const std::string &code,
                                      const std::string &languageName) {
  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    if (auto backend = it->second.lock()) {
      backend->executeString(code);
    } else {
      std::cerr << "[PhScriptingServer] Backend '" << languageName
                << "' has expired and will be removed" << std::endl;
      _languageBackends.erase(it);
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

  std::string languageName;
  if (extension == ".py" || extension == ".pyw") {
    languageName = "python";
  } else if (extension == ".js") {
    languageName = "javascript";
  } else if (extension == ".lua") {
    languageName = "lua";
  }
  // Add other language mappings as needed

  if (languageName.empty()) {
    std::cerr << "[PhScriptingServer] Unknown file extension: " << extension
              << std::endl;
    return;
  }

  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    if (auto backend = it->second.lock()) {
      backend->executeFile(path);
    } else {
      std::cerr << "[PhScriptingServer] Backend '" << languageName
                << "' has expired" << std::endl;
      _languageBackends.erase(it);
    }
  } else {
    std::cerr << "[PhScriptingServer] No backend for language '" << languageName
              << "'" << std::endl;
  }
}

bool PhScriptingServer::hasLanguage(const std::string &languageName) {
  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    return !it->second.expired();
  }
  return false;
}

/*std::vector<std::string> PhScriptingServer::getRegisteredLanguages() {
  std::vector<std::string> languages;
  for (auto it = _languageBackends.begin(); it != _languageBackends.end();) {
    if (!it->second.expired()) {
      languages.push_back(it->first);
      ++it;
    } else {
      it = _languageBackends.erase(it);
    }
  }
  return languages;
}*/

#include "PhScriptingServer.hpp"
#include <filesystem>
#include <iostream>

PH_REGISTER_CLASS(PhScriptingServer)

PhScriptingServer::PhScriptingServer() {}
PhScriptingServer::~PhScriptingServer() {}

bool PhScriptingServer::initialize() {
  std::cout << "PhScriptingServer initialized." << std::endl;
  return true;
}

void PhScriptingServer::finalize() {
  std::cout << "PhScriptingServer finalized." << std::endl;
  _languageBackends.clear();
}

void PhScriptingServer::registerLanguageBackend(
    const std::shared_ptr<PhScriptingLanguage> &backend) {
  if (!backend)
    return;
  const std::string &name = backend->getName();
  if (_languageBackends.count(name)) {
    std::cerr << "Scripting language '" << name << "' is already registered."
              << std::endl;
    return;
  }
  std::cout << "Registering scripting language backend: " << name << std::endl;
  _languageBackends[name] =
      backend; // shared_ptr is implicitly converted to weak_ptr
}

void PhScriptingServer::executeString(const std::string &code,
                                      const std::string &languageName) {
  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    // Lock the weak_ptr to get a temporary shared_ptr, ensuring the object
    // still exists
    if (auto backend_sp = it->second.lock()) {
      backend_sp->executeString(code);
    } else {
      // The backend has expired (e.g., plugin was unloaded), remove it
      std::cerr << "Backend '" << languageName
                << "' has expired and will be removed." << std::endl;
      _languageBackends.erase(it);
    }
  } else {
    std::cerr << "Scripting language '" << languageName << "' not found."
              << std::endl;
  }
}

void PhScriptingServer::executeFile(const std::string &path) {
  std::filesystem::path fs_path(path);
  std::string extension = fs_path.extension().string();

  std::string languageName;
  if (extension == ".py")
    languageName = "python";
  // ... other languages

  if (languageName.empty()) {
    std::cerr << "Could not determine scripting language for file: " << path
              << std::endl;
    return;
  }

  auto it = _languageBackends.find(languageName);
  if (it != _languageBackends.end()) {
    if (auto backend_sp = it->second.lock()) {
      backend_sp->executeFile(path);
    } else {
      std::cerr << "Backend '" << languageName
                << "' has expired and will be removed." << std::endl;
      _languageBackends.erase(it);
    }
  } else {
    std::cerr << "Scripting language '" << languageName
              << "' not found for file " << path << std::endl;
  }
}

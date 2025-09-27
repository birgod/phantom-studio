#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <vector>

class PhScriptingLanguage;

class PH_API PhScriptingServer : public PhServerInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptingServer();
  ~PhScriptingServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhScriptingServer(const PhScriptingServer &) = delete;
  PhScriptingServer &operator=(const PhScriptingServer &) = delete;
  PhScriptingServer(PhScriptingServer &&) = delete;
  PhScriptingServer &operator=(PhScriptingServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerLanguage(const std::shared_ptr<PhScriptingLanguage> &backend);
  void unregisterLanguage(const std::string &languageName);
  void executeString(const std::string &code, const std::string &languageName);
  void executeFile(const std::string &path);
  bool hasLanguage(const std::string &languageName) const;
  // std::vector<std::string> getRegisteredLanguages() const;
};

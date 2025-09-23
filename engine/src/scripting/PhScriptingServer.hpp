#pragma once

#include "PhObject.hpp"
#include "PhScriptingLanguage.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <unordered_map>

class PH_API PhScriptingServer : public PhServerInterface, public PhObject {
public:
  PhScriptingServer() = default;
  virtual ~PhScriptingServer() = default;

  bool initialize();
  void finalize();

  void registerLanguage(const std::shared_ptr<PhScriptingLanguage> &backend);
  void unregisterLanguage(const std::string &languageName);
  void executeString(const std::string &code, const std::string &languageName);
  void executeFile(const std::string &path);
  bool hasLanguage(const std::string &languageName);
  // PH_METHOD(std::vector<std::string>, getRegisteredLanguages);

private:
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      _languageBackends;
};

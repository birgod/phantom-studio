#pragma once

#include "PhScriptingLanguage.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <unordered_map>

class PH_API PhScriptingServer : public PhServerInterface {
  PH_CLASS(PhScriptingServer, PhServerInterface)

public:
  PhScriptingServer() = default;
  virtual ~PhScriptingServer() = default;

  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);

  PH_METHOD(void, registerLanguage,
            const std::shared_ptr<PhScriptingLanguage> &backend);
  PH_METHOD(void, unregisterLanguage, const std::string &languageName);
  PH_METHOD(void, executeString, const std::string &code,
            const std::string &languageName);
  PH_METHOD(void, executeFile, const std::string &path);
  PH_METHOD(bool, hasLanguage, const std::string &languageName);
  // PH_METHOD(std::vector<std::string>, getRegisteredLanguages);

private:
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      _languageBackends;
};

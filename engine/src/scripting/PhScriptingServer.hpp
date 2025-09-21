#pragma once

#include "PhScriptingLanguage.hpp"
#include "PhServer.hpp"
#include <memory> // for std::weak_ptr and std::shared_ptr
#include <string>
#include <unordered_map>

class PH_API PhScriptingServer : public PhServer {
  PH_CLASS(PhScriptingServer, PhServer)

public:
  PhScriptingServer();
  ~PhScriptingServer() override;

  // PhServer interface
  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);

  // Scripting interface
  // Now accepts a shared_ptr and can be a PH_METHOD
  PH_METHOD(void, registerLanguageBackend,
            const std::shared_ptr<PhScriptingLanguage> &backend);

  PH_METHOD(void, executeString, const std::string &code,
            const std::string &languageName);
  PH_METHOD(void, executeFile, const std::string &path);

private:
  std::unordered_map<std::string, std::weak_ptr<PhScriptingLanguage>>
      _languageBackends;
};

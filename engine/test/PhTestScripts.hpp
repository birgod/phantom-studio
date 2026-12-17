#pragma once

#include "reflection/PhReflection.hpp"
#include "resource/script/PhScriptResource.hpp"
#include "scripting/PhScriptHost.hpp"

#include <memory>
#include <string>

// A script asset held only in memory, for a test that runs code with no
// project around it: what an object runs is always a script asset.
inline std::shared_ptr<PhScriptResource>
phTestScript(const std::string &code, const std::string &language) {
  auto script = std::make_shared<PhScriptResource>();
  script->setLanguage(language);
  script->setText(code);
  return script;
}

// The same, as what a script host is given.
inline PhRef<PhScriptResource> phTestScriptRef(const std::string &code,
                                               const std::string &language) {
  return PhRef<PhScriptResource>(phTestScript(code, language));
}

// New text for the script a host already runs, as an edit to its file would be.
inline void phEditTestScript(PhScriptHost &host, const std::string &code) {
  if (auto script = host.scriptAsset().shared())
    script->setText(code);
}

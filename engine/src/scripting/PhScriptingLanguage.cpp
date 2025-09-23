#include "PhReflection.hpp"
#include <PhScriptingLanguage.hpp>

PH_REGISTRATION {
  PhType<PhScriptingLanguage>("PhScriptingLanguage")
      .method("getName", &PhScriptingLanguage::getName)
      .method("getExtension", &PhScriptingLanguage::getExtension)
      .method("executeString", &PhScriptingLanguage::executeString)
      .method("executeFile", &PhScriptingLanguage::executeFile);
}

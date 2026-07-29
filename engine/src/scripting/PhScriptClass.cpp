#include "PhScriptClass.hpp"
#include "PhReflection.hpp"
#include <algorithm>

const PhScriptProperty *
PhScriptClass::findProperty(const std::string &name) const {
  auto it = std::ranges::find(properties, name, &PhScriptProperty::name);
  return it == properties.end() ? nullptr : &*it;
}

bool PhScriptClass::hasMethod(const std::string &name) const {
  return std::ranges::any_of(
      methods, [&name](const PhScriptMethod &m) { return m.name == name; });
}

PH_REGISTRATION {
  PhType<PhScriptProperty>("PhScriptProperty")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptProperty::name)
      .property("defaultValue", &PhScriptProperty::defaultValue)
      .property("readOnly", &PhScriptProperty::readOnly);

  PhType<PhScriptMethod>("PhScriptMethod")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptMethod::name)
      .property("parameterCount", &PhScriptMethod::parameterCount);

  PhType<PhScriptClass>("PhScriptClass")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptClass::name)
      .property("moduleId", &PhScriptClass::moduleId)
      .property("baseTypeName", &PhScriptClass::baseTypeName)
      .method("hasMethod", &PhScriptClass::hasMethod)
      .params({"name"});
}

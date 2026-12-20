#include "scripting/PhScriptClass.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>

const PhScriptProperty *
PhScriptClass::findProperty(const std::string &name) const {
  auto it = std::ranges::find(properties, name, &PhScriptProperty::name);
  return it == properties.end() ? nullptr : &*it;
}

const PhScriptSignal *PhScriptClass::findSignal(std::string_view name) const {
  auto it = std::ranges::find(declaredSignals, name, &PhScriptSignal::name);
  return it == declaredSignals.end() ? nullptr : &*it;
}

const PhScriptPort *PhScriptClass::findPort(const std::string &name) const {
  auto it = std::ranges::find(ports, name, &PhScriptPort::name);
  return it == ports.end() ? nullptr : &*it;
}

bool PhScriptClass::hasMethod(const std::string &name) const {
  return std::ranges::any_of(
      methods, [&name](const PhScriptMethod &m) { return m.name == name; });
}

PH_REGISTRATION {
  PhType<PhScriptProperty>("ScriptProperty")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptProperty::name)
      .property("defaultValue", &PhScriptProperty::defaultValue)
      .property("readOnly", &PhScriptProperty::readOnly);

  PhType<PhScriptPort>("ScriptPort")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptPort::name)
      .property("output", &PhScriptPort::output)
      .property("exec", &PhScriptPort::exec)
      .property("defaultValue", &PhScriptPort::defaultValue)
      .property("dataType", &PhScriptPort::dataType);

  PhType<PhScriptParameter>("ScriptParameter")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptParameter::name)
      .property("typeName", &PhScriptParameter::typeName)
      .property("elementType", &PhScriptParameter::elementType);

  PhType<PhScriptMethod>("ScriptMethod")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptMethod::name)
      .property("description", &PhScriptMethod::description)
      .property("parameters", &PhScriptMethod::parameters)
      .property("returnTypeName", &PhScriptMethod::returnTypeName)
      .property("returnsNothing", &PhScriptMethod::returnsNothing);

  PhType<PhScriptClass>("ScriptClass")
      .module("Scripting")
      .constructor<>()
      .property("name", &PhScriptClass::name)
      .property("moduleId", &PhScriptClass::moduleId)
      .property("baseTypeName", &PhScriptClass::baseTypeName)
      .property("description", &PhScriptClass::description)
      .method("hasMethod", &PhScriptClass::hasMethod)
      .params({"name"});
}

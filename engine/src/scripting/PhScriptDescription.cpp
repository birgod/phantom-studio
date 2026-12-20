#include "scripting/PhScriptDescription.hpp"

#include "reflection/PhMeta.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scripting/PhScriptMeta.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <map>
#include <memory>

namespace {

// A type by the name the library gave it. Unresolvable ones are left null and
// the member is skipped rather than guessed at.
PhTypeInfo *typeNamed(const std::string &name) {
  if (name.empty())
    return nullptr;
  if (name == "bool")
    return PhTypeRegistry::getType<bool>();
  if (name == "int")
    return PhTypeRegistry::getType<int64_t>();
  if (name == "double")
    return PhTypeRegistry::getType<double>();
  if (name == "string")
    return PhTypeRegistry::getType<std::string>();
  // Every list is the same type: the engine has no vector<T> to instantiate
  // from a name it learns at runtime, so a list is an ordered run of variants
  // and what it holds travels beside it (PhMeta::ElementType).
  if (name == "list")
    return PhTypeRegistry::getType<std::vector<PhVariant>>();
  // Keyed by text for the same reason a list is type-erased: what the keys are
  // is a property of the script, not of the engine's container.
  if (name == "dict")
    return PhTypeRegistry::getType<std::map<std::string, PhVariant>>();
  return PhTypeRegistry::findType(name);
}

class Reader {
public:
  Reader(const PhScriptDefaultReader &readDefault,
         const std::vector<PhScriptEnum> &enums)
      : _readDefault(readDefault), _enums(enums) {}

  PhScriptDescription::Class read(const PhArchive &entry) const {
    PhScriptDescription::Class out;
    PhScriptClass &cls = out.declared;
    cls.name = entry.value("name", "");
    cls.baseTypeName = entry.value("baseTypeName", "");
    cls.description = entry.value("description", "");
    out.sourceFile = entry.value("sourceFile", "");
    out.defaults = entry.value("defaults", int64_t{0});
    for (const PhArchive &member : entry["properties"].elements())
      if (PhScriptProperty property = readProperty(member, out.defaults);
          !property.name.empty() &&
          (property.type || !property.typeName.empty()))
        cls.properties.push_back(std::move(property));
    for (const PhArchive &member : entry["methods"].elements())
      if (PhScriptMethod method = readMethod(member); !method.name.empty())
        cls.methods.push_back(std::move(method));
    for (const PhArchive &member : entry["signals"].elements()) {
      PhScriptSignal signal;
      signal.name = member.value("name", "");
      signal.description = member.value("description", "");
      const std::string carried = member.value("type", "");
      signal.carriesNothing = carried == "void";
      readType(carried, signal.type, signal.typeName);
      if (!signal.name.empty())
        cls.declaredSignals.push_back(std::move(signal));
    }
    for (const PhArchive &member : entry["ports"].elements())
      if (PhScriptPort port = readPort(member); !port.name.empty())
        cls.ports.push_back(std::move(port));
    return out;
  }

private:
  // Whether a name is an enum's. The library's own are asked of the library:
  // they are registered only after it has been read.
  bool isEnum(const std::string &name) const {
    if (std::ranges::find(_enums, name, &PhScriptEnum::name) != _enums.end())
      return true;
    const PhTypeInfo *type = PhTypeRegistry::findType(name);
    return type && type->isEnum();
  }

  // An enum is held as the number behind its value, and named beside it. So is
  // a class nothing has registered yet: this library's own are, after it has
  // been read.
  void readType(const std::string &name, PhTypeInfo *&type,
                std::string &typeName) const {
    if (isEnum(name)) {
      typeName = name;
      type = PhTypeRegistry::getType<int64_t>();
      return;
    }
    type = typeNamed(name);
    if (!type && name != "void")
      typeName = name;
  }

  // Absent or null becomes a zero of the right kind rather than nothing at all:
  // a property with no value has no type to show, and the editor would have
  // nothing to offer for it.
  static PhVariant valueOf(const PhArchive &value, const PhTypeInfo *type) {
    if (type == PhTypeRegistry::getType<bool>())
      return PhVariant(value.isBool() ? value.asBool() : false);
    if (type == PhTypeRegistry::getType<int64_t>())
      return PhVariant(value.isNumber() ? value.asInt() : int64_t{0});
    if (type == PhTypeRegistry::getType<double>())
      return PhVariant(value.isNumber() ? value.asDouble() : 0.0);
    if (type == PhTypeRegistry::getType<std::string>())
      return PhVariant(value.asString());
    if (value.isArray() || value.isObject())
      return value.toVariant();
    return {};
  }

  PhScriptProperty readProperty(const PhArchive &member,
                                int64_t defaults) const {
    PhScriptProperty property;
    property.name = member.value("name", "");
    readType(member.value("type", ""), property.type, property.typeName);
    property.defaultValue =
        member["default"].isNull() && defaults != 0 && _readDefault
            ? _readDefault(defaults, property.name)
            : valueOf(member["default"], property.type);
    // Editor hints, in whatever shape the script wrote them. Not checked
    // against a list of known keys: native properties are not either, and a
    // panel that learns a new hint should not need this to change.
    for (const auto &[key, value] : member["meta"].members()) {
      if (key == PhMeta::ElementType.name && isEnum(value.asString()))
        // The rows of a list of them are numbers.
        property.metadata.emplace_back(key, PhVariant(std::string("int")));
      else if (PhVariant hint = value.toVariant(); hint.isValid())
        property.metadata.emplace_back(key, std::move(hint));
    }
    if (const std::string text = member.value("description", ""); !text.empty())
      property.metadata.emplace_back(PhMeta::Description.name, PhVariant(text));
    return property;
  }

  PhScriptMethod readMethod(const PhArchive &member) const {
    PhScriptMethod method;
    method.name = member.value("name", "");
    method.description = member.value("description", "");
    const std::string returned = member.value("returns", "");
    method.returnsNothing = returned == "void";
    readType(returned, method.returnType, method.returnTypeName);
    for (const PhArchive &entry : member["parameters"].elements()) {
      PhScriptParameter &parameter = method.parameters.emplace_back();
      parameter.name = entry.value("name", "");
      parameter.elementType = entry.value("elementType", "");
      readType(entry.value("type", ""), parameter.type, parameter.typeName);
      if (const PhArchive *value = entry.find("default"))
        parameter.defaultValue =
            value->isNull() ? PhVariant() : valueOf(*value, parameter.type);
    }
    return method;
  }

  // Unlike a property, one whose type nothing here names still counts: it
  // connects as "any", and dropping it would lose the wire the graph was drawn
  // with.
  PhScriptPort readPort(const PhArchive &member) const {
    PhScriptPort port;
    port.name = member.value("name", "");
    port.output = member.value("output", false);
    port.exec = member.value("exec", false);
    port.dataType = member.value("dataType", "");
    if (!port.exec) {
      std::string typeName;
      readType(member.value("type", ""), port.type, typeName);
      if (port.type)
        port.defaultValue = valueOf(member["default"], port.type);
    }
    return port;
  }

  const PhScriptDefaultReader &_readDefault;
  const std::vector<PhScriptEnum> &_enums;
};

} // namespace

PhScriptDescription
phReadScriptDescription(const PhArchive &described, const std::string &module,
                        const PhScriptDefaultReader &readDefault) {
  PhScriptDescription out;
  for (const PhArchive &entry : described["enums"].elements()) {
    PhScriptEnum declared;
    declared.name = entry.value("name", "");
    declared.moduleId = module;
    for (const PhArchive &value : entry["values"].elements())
      declared.values.emplace_back(value.value("name", ""),
                                   value.value("value", int64_t{0}));
    if (declared.isValid())
      out.enums.push_back(std::move(declared));
  }
  const Reader reader(readDefault, out.enums);
  for (const PhArchive &entry : described["classes"].elements())
    out.classes.push_back(reader.read(entry));
  return out;
}

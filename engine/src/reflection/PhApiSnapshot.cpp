#include "reflection/PhApiSnapshot.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhConstantInfo.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhParameterInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <type_traits>
#include <typeinfo>

namespace {

bool wanted(const PhModuleInfo *module,
            const std::vector<std::string> &modules) {
  if (!module)
    return false;
  return modules.empty() ||
         std::ranges::find(modules, module->name()) != modules.end();
}

std::vector<PhTypeInfo *> typesOf(const std::vector<std::string> &modules) {
  std::vector<PhTypeInfo *> types;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes())
    if (!type->isEnum() && wanted(type->module(), modules))
      types.push_back(type);
  std::ranges::sort(types, {}, &PhTypeInfo::qualifiedName);
  return types;
}

std::string typeOf(const std::type_info *id) {
  if (!id || *id == typeid(void))
    return "void";
  // A parameter is recorded as what it points at, so const char * reads as
  // char -- text, as the bindings already take it.
  if (*id == typeid(char))
    return "string";
  if (std::string integer = PhTypeTraits::integerName(*id); !integer.empty())
    return integer;
  if (auto *enumInfo = PhTypeRegistry::findEnumInfo(id))
    return enumInfo->name();
  return phApiTypeName(PhTypeRegistry::findType(id));
}

// A property's type as a script sees it: a reference or an enum stored as its
// integer says what it refers to.
std::string propertyType(const PhPropertyInfo &property) {
  if (const std::string ref = property.metaString(PhMeta::RefType);
      !ref.empty())
    return "Ref<" + ref + ">";
  if (const std::string element = property.metaString(PhMeta::RefElement);
      !element.empty())
    return "List<Ref<" + element + ">>";
  if (const std::string enumName = property.metaString(PhMeta::Enum);
      !enumName.empty())
    return enumName;
  return phApiTypeName(property.type());
}

std::string parameters(const PhCallableInfo &callable) {
  std::string out;
  const auto &params = callable.parameters();
  for (size_t i = 0; i < params.size(); ++i) {
    if (i)
      out += ", ";
    out += (params[i].name().empty() ? "arg" + std::to_string(i)
                                     : params[i].name()) +
           ": " + typeOf(params[i].typeId());
    if (params[i].hasDefaultValue())
      out += " = default";
  }
  return out;
}

std::string flags(std::initializer_list<std::pair<bool, const char *>> each) {
  std::string out;
  for (const auto &[on, name] : each)
    if (on)
      out += std::string(" [") + name + "]";
  return out;
}

bool lowerCamel(const std::string &name) {
  return !name.empty() && std::islower(static_cast<unsigned char>(name[0])) &&
         std::ranges::all_of(
             name, [](unsigned char c) { return std::isalnum(c) != 0; });
}

bool upperCamel(const std::string &name) {
  return !name.empty() && std::isupper(static_cast<unsigned char>(name[0])) &&
         std::ranges::all_of(
             name, [](unsigned char c) { return std::isalnum(c) != 0; });
}

// A name every binding can spell: letters, digits and underscores, not
// starting with a digit.
bool identifier(const std::string &name) {
  return !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0])) &&
         std::ranges::all_of(name, [](unsigned char c) {
           return std::isalnum(c) != 0 || c == '_';
         });
}

bool startsWithWord(const std::string &name, const std::string &word) {
  return name.size() > word.size() && name.starts_with(word) &&
         std::isupper(static_cast<unsigned char>(name[word.size()]));
}

// A number named as an angle: a scalar, or a vector of them (Euler angles).
bool isAngle(const PhPropertyInfo &property) {
  static const std::regex angle(
      "(^|[a-z])(Angle|Fov|Yaw|Pitch|Tilt|Euler)([A-Z]|$)|"
      "^(angle|fov|fieldOfView|yaw|pitch|roll|tilt|euler)([A-Z]|$)|"
      "^rotation$");
  const std::string type = propertyType(property);
  const bool number = type == "float" || type == "double" ||
                      type.starts_with("Vector2") ||
                      type.starts_with("Vector3");
  return number && std::regex_search(property.name(), angle);
}

// The enums of the modules, the inner ones of their types too, by name.
std::vector<PhEnumInfo *> enumsOf(const std::vector<std::string> &modules) {
  std::set<PhEnumInfo *> found;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!wanted(type->module(), modules))
      continue;
    if (type->isEnum() && type->enumInfo())
      found.insert(type->enumInfo());
    if (!type->isEnum())
      for (PhEnumInfo *inner : type->innerEnums())
        found.insert(inner);
  }
  std::vector<PhEnumInfo *> enums(found.begin(), found.end());
  std::ranges::sort(enums, {}, &PhEnumInfo::name);
  return enums;
}

} // namespace

std::string phApiTypeName(const PhTypeInfo *type) {
  if (!type)
    return "?";
  if (std::string integer = PhTypeTraits::integerName(type->typeInfo());
      !integer.empty())
    return integer;
  const std::string &name = type->name();
  if (type->isContainer()) {
    const PhContainerInfo *container = type->containerInfo();
    // An element that is a pointer is named by what it points at.
    const auto named = [](const std::type_info *id, const PhTypeInfo *object) {
      return object ? phApiTypeName(object) : typeOf(id);
    };
    if (container && container->type() == PhContainerType::Associative)
      return "Map<" + typeOf(container->keyTypeId()) + ", " +
             named(container->valueTypeId(), container->valueObjectType()) +
             ">";
    if (container)
      return "List<" +
             named(container->elementTypeId(), container->elementObjectType()) +
             ">";
  }
  if (name == "std::string" || name.find("basic_string") != std::string::npos)
    return "string";
  return name;
}

std::string phApiSnapshot(const std::vector<std::string> &modules) {
  std::ostringstream out;
  for (PhTypeInfo *type : typesOf(modules)) {
    std::vector<std::string> bases;
    for (const PhBaseClassInfo &base : type->baseClasses())
      bases.push_back(phApiTypeName(base.type()));
    out << "type " << type->qualifiedName();
    for (size_t i = 0; i < bases.size(); ++i)
      out << (i ? ", " : " : ") << bases[i];
    out << flags({{type->isAbstract(), "abstract"},
                  {type->isScriptable(), "scriptable"}})
        << '\n';

    std::vector<std::string> lines;
    for (const PhConstructorInfo &ctor : type->constructors())
      lines.push_back("  constructor(" + parameters(ctor) + ")");
    for (const PhPropertyInfo &property : type->properties())
      lines.push_back(
          "  property " + property.name() + ": " + propertyType(property) +
          (property.hasMetadata(PhMeta::Unit)
               ? " [" + property.metaString(PhMeta::Unit) + "]"
               : std::string()) +
          flags({{property.isReadOnly(), "readonly"},
                 {property.hasMetadata(PhMeta::Transient), "transient"}}));
    for (const PhMethodInfo &method : type->methods())
      lines.push_back("  method " + method.name() + "(" + parameters(method) +
                      ") -> " + typeOf(method.returnTypeId()) +
                      flags({{method.isStatic(), "static"},
                             {method.hasMetadata(PhMeta::Internal), "internal"},
                             {method.hasMetadata(PhMeta::ReadOnly), "reads"}}));
    for (const PhSignalInfo &signal : type->signalInfos())
      lines.push_back("  signal " + signal.name() + "(" +
                      typeOf(signal.eventTypeId()) + ")");
    std::ranges::sort(lines);
    for (const std::string &line : lines)
      out << line << '\n';
  }

  for (PhEnumInfo *enumInfo : enumsOf(modules)) {
    out << "enum " << enumInfo->name()
        << flags({{enumInfo->isFlags(), "flags"}}) << ':';
    for (const auto &value : enumInfo->values())
      out << ' ' << value.name() << '=' << value.value();
    out << '\n';
  }

  std::vector<PhModuleInfo *> all;
  for (PhModuleInfo *module : PhTypeRegistry::allModules())
    if (wanted(module, modules) &&
        (!module->constants().empty() || !module->functions().empty()))
      all.push_back(module);
  std::ranges::sort(all, {}, &PhModuleInfo::name);
  for (PhModuleInfo *module : all) {
    out << "module " << module->name() << '\n';
    std::vector<std::string> lines;
    for (const PhConstantInfo &constant : module->constants())
      lines.push_back("  constant " + constant.name() + ": " +
                      phApiTypeName(constant.type()));
    for (const PhMethodInfo &function : module->functions())
      lines.push_back("  function " + function.name() + "(" +
                      parameters(function) + ") -> " +
                      typeOf(function.returnTypeId()));
    std::ranges::sort(lines);
    for (const std::string &line : lines)
      out << line << '\n';
  }
  return out.str();
}

// Every member a base declares, nearest base first: what a derived type's own
// member of that name would hide.
namespace {
struct Inherited {
  std::string where;
  const PhPropertyInfo *property = nullptr;
};
void collectInherited(const PhTypeInfo &type,
                      std::map<std::string, Inherited> &members) {
  for (const PhBaseClassInfo &base : type.baseClasses()) {
    const PhTypeInfo *baseType = base.type();
    if (!baseType)
      continue;
    for (const PhPropertyInfo &property : baseType->properties())
      members.try_emplace(property.name(),
                          Inherited{baseType->name(), &property});
    for (const PhMethodInfo &method : baseType->methods())
      members.try_emplace(method.name(), Inherited{baseType->name()});
    collectInherited(*baseType, members);
  }
}
} // namespace

std::vector<PhApiFinding> phApiLint(const std::vector<std::string> &modules) {
  std::vector<PhApiFinding> findings;
  const auto find = [&](std::string where, std::string rule) {
    findings.push_back({std::move(where), std::move(rule)});
  };

  for (PhTypeInfo *type : typesOf(modules)) {
    const std::string at = type->qualifiedName();
    if (!upperCamel(type->name()))
      find(at, "a type is named in UpperCamelCase");
    if (startsWithWord(type->name(), "Ph"))
      find(at, "a type's name has no Ph prefix (typeNameOf strips it)");

    for (const PhPropertyInfo &property : type->properties()) {
      const std::string where = at + "." + property.name();
      if (!lowerCamel(property.name()))
        find(where, "a member is named in lowerCamelCase");
      if (startsWithWord(property.name(), "get") ||
          startsWithWord(property.name(), "set"))
        find(where, "a property is named as what it is, not as its accessor");
      if (propertyType(property).find('?') != std::string::npos)
        find(where, "a property's type is reflected");
      if (isAngle(property) && !property.hasMetadata(PhMeta::Unit))
        find(where, "an angle says its unit (PhMeta::Unit, degrees)");
    }
    // One name is one member: C# and Rust keep the first of two, and a
    // derived type's member hides a base's (C++ answers by the pointer's
    // type). Overriding is fine: a method over a method, a property over a
    // property of the same type.
    std::set<std::string> propertyNames;
    for (const PhPropertyInfo &property : type->properties())
      propertyNames.insert(property.name());
    std::map<std::string, Inherited> inherited;
    collectInherited(*type, inherited);
    for (const PhPropertyInfo &property : type->properties())
      if (auto it = inherited.find(property.name());
          it != inherited.end() &&
          !(it->second.property && property.type() &&
            it->second.property->type() == property.type()))
        find(at + "." + property.name(),
             "a member does not reuse a name of its base (" + it->second.where +
                 ")");
    // The panel calls it by name and shows nothing when it is not there.
    for (const PhPropertyInfo &property : type->properties()) {
      if (!property.hasMetadata(PhMeta::OptionsMethod))
        continue;
      const std::string method =
          property.getMetadata(PhMeta::OptionsMethod).toString();
      const auto base = inherited.find(method);
      if (!type->hasMethod(method) &&
          (base == inherited.end() || base->second.property))
        find(at + "." + property.name(),
             "an options method names a method of the type (" + method + ")");
      else if (!method.ends_with("Options"))
        find(at + "." + property.name(),
             "an options method is named <what>Options (" + method + ")");
    }
    for (const PhMethodInfo &method : type->methods()) {
      const std::string where = at + "." + method.name() + "()";
      if (propertyNames.contains(method.name()))
        find(where, "a name is a property or a method, not both");
      else if (auto it = inherited.find(method.name());
               it != inherited.end() && it->second.property)
        find(where, "a member does not reuse a name of its base (" +
                        it->second.where + ")");
    }
    std::set<std::string> hooks;
    for (const PhScriptHookInfo &hook : type->scriptHooks())
      hooks.insert(hook.signature.name());
    for (const PhMethodInfo &method : type->methods()) {
      const std::string where = at + "." + method.name() + "()";
      if (!lowerCamel(method.name()))
        find(where, "a member is named in lowerCamelCase");
      // `get` is for lookups by an argument; a read with none is a noun.
      if (startsWithWord(method.name(), "get") && method.parameters().empty())
        find(where, "a read with no argument is named as what it answers");
      if (startsWithWord(method.name(), "on") && !hooks.contains(method.name()))
        find(where, "on* is a hook a script overrides (virtual_method)");
      if ((parameters(method) + typeOf(method.returnTypeId())).find('?') !=
          std::string::npos)
        find(where, "a method's parameter and return types are reflected");
      for (const PhParameterInfo &param : method.parameters())
        if (!param.name().empty() && !lowerCamel(param.name()))
          find(where + " " + param.name(),
               "a parameter is named in lowerCamelCase");
    }
  }
  // A script spells an enum's values as identifiers: the bindings leave out
  // one that is not, and an enum left with none breaks the Rust crate.
  for (PhEnumInfo *enumInfo : enumsOf(modules))
    for (const auto &value : enumInfo->values())
      if (!identifier(value.name()))
        find(enumInfo->name() + "." + value.name(),
             "an enum value is named as an identifier");
  return findings;
}

PhApiCoverage phApiCoverage(const std::vector<std::string> &modules) {
  PhApiCoverage coverage;
  const auto described = [](const PhMetadataHolder &holder) {
    return !holder.metaString(PhMeta::Description).empty();
  };
  for (PhTypeInfo *type : typesOf(modules)) {
    ++coverage.types;
    coverage.typesDescribed += described(*type) ? 1 : 0;
    for (const PhPropertyInfo &property : type->properties()) {
      ++coverage.properties;
      coverage.propertiesDescribed += described(property) ? 1 : 0;
    }
    for (const PhMethodInfo &method : type->methods()) {
      if (method.hasMetadata(PhMeta::Internal))
        continue;
      ++coverage.methods;
      coverage.methodsDescribed += described(method) ? 1 : 0;
    }
  }
  return coverage;
}

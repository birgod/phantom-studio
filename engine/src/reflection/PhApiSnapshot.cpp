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

#include <algorithm>
#include <cctype>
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
         std::ranges::find(modules, module->getName()) != modules.end();
}

// An integer named the same on every platform: by its size and sign, as Linux
// and macOS on 64 bits spell it (int64_t is long, size_t unsigned long). The
// compiler's own name differs -- MSVC says __int64 and its long is 32 bits --
// and the snapshot is one file for every platform. Empty for anything else.
template <typename... Ts> std::string integerName(const std::type_info &id) {
  std::string name;
  const auto one = [&]<typename T>() {
    if (!name.empty() || id != typeid(T))
      return;
    const char *const names[] = {"char", "short", "int", "long"};
    const size_t rank = sizeof(T) == 1   ? 0
                        : sizeof(T) == 2 ? 1
                        : sizeof(T) == 4 ? 2
                                         : 3;
    name = std::string(std::is_signed_v<T> ? (rank == 0 ? "signed " : "")
                                           : "unsigned ") +
           names[rank];
  };
  (one.template operator()<Ts>(), ...);
  return name;
}

std::string integerName(const std::type_info &id) {
  return integerName<signed char, unsigned char, short, unsigned short, int,
                     unsigned int, long, unsigned long, long long,
                     unsigned long long>(id);
}

std::vector<PhTypeInfo *> typesOf(const std::vector<std::string> &modules) {
  std::vector<PhTypeInfo *> types;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes())
    if (!type->isEnum() && wanted(type->getModule(), modules))
      types.push_back(type);
  std::ranges::sort(types, {}, &PhTypeInfo::getQualifiedName);
  return types;
}

std::string typeOf(const std::type_info *id) {
  if (!id || *id == typeid(void))
    return "void";
  // A parameter is recorded as what it points at, so const char * reads as
  // char -- text, as the bindings already take it.
  if (*id == typeid(char))
    return "string";
  if (std::string integer = integerName(*id); !integer.empty())
    return integer;
  if (auto *enumInfo = PhTypeRegistry::getEnumInfo(id))
    return enumInfo->getName();
  return phApiTypeName(PhTypeRegistry::getType(id));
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
  return phApiTypeName(property.getType());
}

std::string parameters(const PhCallableInfo &callable) {
  std::string out;
  const auto &params = callable.getParameters();
  for (size_t i = 0; i < params.size(); ++i) {
    if (i)
      out += ", ";
    out += (params[i].getName().empty() ? "arg" + std::to_string(i)
                                        : params[i].getName()) +
           ": " + typeOf(params[i].getTypeId());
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
  return number && std::regex_search(property.getName(), angle);
}

} // namespace

std::string phApiTypeName(const PhTypeInfo *type) {
  if (!type)
    return "?";
  if (std::string integer = integerName(type->getTypeInfo()); !integer.empty())
    return integer;
  const std::string &name = type->getName();
  if (type->isContainer()) {
    const PhContainerInfo *container = type->getContainerInfo();
    // An element that is a pointer is named by what it points at.
    const auto named = [](const std::type_info *id, const PhTypeInfo *object) {
      return object ? phApiTypeName(object) : typeOf(id);
    };
    if (container && container->getType() == PhContainerType::Associative)
      return "Map<" + typeOf(container->getKeyTypeId()) + ", " +
             named(container->getValueTypeId(),
                   container->getValueObjectType()) +
             ">";
    if (container)
      return "List<" +
             named(container->getElementTypeId(),
                   container->getElementObjectType()) +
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
    for (const PhBaseClassInfo &base : type->getBaseClasses())
      bases.push_back(phApiTypeName(base.getType()));
    out << "type " << type->getQualifiedName();
    for (size_t i = 0; i < bases.size(); ++i)
      out << (i ? ", " : " : ") << bases[i];
    out << flags({{type->isAbstract(), "abstract"},
                  {type->isScriptable(), "scriptable"}})
        << '\n';

    std::vector<std::string> lines;
    for (const PhConstructorInfo &ctor : type->getConstructors())
      lines.push_back("  constructor(" + parameters(ctor) + ")");
    for (const PhPropertyInfo &property : type->getProperties())
      lines.push_back(
          "  property " + property.getName() + ": " + propertyType(property) +
          (property.hasMetadata(PhMeta::Unit)
               ? " [" + property.metaString(PhMeta::Unit) + "]"
               : std::string()) +
          flags({{property.isReadOnly(), "readonly"},
                 {property.hasMetadata(PhMeta::Transient), "transient"}}));
    for (const PhMethodInfo &method : type->getMethods())
      lines.push_back("  method " + method.getName() + "(" +
                      parameters(method) + ") -> " +
                      typeOf(method.getReturnTypeId()) +
                      flags({{method.isStatic(), "static"},
                             {method.hasMetadata(PhMeta::Internal), "internal"},
                             {method.hasMetadata(PhMeta::ReadOnly), "reads"}}));
    for (const PhSignalInfo &signal : type->getSignals())
      lines.push_back("  signal " + signal.getName() + "(" +
                      typeOf(signal.getEventTypeId()) + ")");
    std::ranges::sort(lines);
    for (const std::string &line : lines)
      out << line << '\n';
  }

  std::set<PhEnumInfo *> enumSet;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (type->isEnum() && type->getEnumInfo() &&
        wanted(type->getModule(), modules))
      enumSet.insert(type->getEnumInfo());
    if (!type->isEnum() && wanted(type->getModule(), modules))
      for (PhEnumInfo *inner : type->getInnerEnums())
        enumSet.insert(inner);
  }
  std::vector<PhEnumInfo *> enums(enumSet.begin(), enumSet.end());
  std::ranges::sort(enums, {}, &PhEnumInfo::getName);
  for (PhEnumInfo *enumInfo : enums) {
    out << "enum " << enumInfo->getName()
        << flags({{enumInfo->isFlags(), "flags"}}) << ':';
    for (const auto &value : enumInfo->getValues())
      out << ' ' << value.getName() << '=' << value.getValue();
    out << '\n';
  }

  std::vector<PhModuleInfo *> all;
  for (PhModuleInfo *module : PhTypeRegistry::getAllModules())
    if (wanted(module, modules) &&
        (!module->getConstants().empty() || !module->getFunctions().empty()))
      all.push_back(module);
  std::ranges::sort(all, {}, &PhModuleInfo::getName);
  for (PhModuleInfo *module : all) {
    out << "module " << module->getName() << '\n';
    std::vector<std::string> lines;
    for (const PhConstantInfo &constant : module->getConstants())
      lines.push_back("  constant " + constant.getName() + ": " +
                      phApiTypeName(constant.getType()));
    for (const PhMethodInfo &function : module->getFunctions())
      lines.push_back("  function " + function.getName() + "(" +
                      parameters(function) + ") -> " +
                      typeOf(function.getReturnTypeId()));
    std::ranges::sort(lines);
    for (const std::string &line : lines)
      out << line << '\n';
  }
  return out.str();
}

std::vector<PhApiFinding> phApiLint(const std::vector<std::string> &modules) {
  std::vector<PhApiFinding> findings;
  const auto find = [&](std::string where, std::string rule) {
    findings.push_back({std::move(where), std::move(rule)});
  };

  for (PhTypeInfo *type : typesOf(modules)) {
    const std::string at = type->getQualifiedName();
    if (!upperCamel(type->getName()))
      find(at, "a type is named in UpperCamelCase");
    if (startsWithWord(type->getName(), "Ph"))
      find(at, "a type's name has no Ph prefix (typeNameOf strips it)");

    for (const PhPropertyInfo &property : type->getProperties()) {
      const std::string where = at + "." + property.getName();
      if (!lowerCamel(property.getName()))
        find(where, "a member is named in lowerCamelCase");
      if (startsWithWord(property.getName(), "get") ||
          startsWithWord(property.getName(), "set"))
        find(where, "a property is named as what it is, not as its accessor");
      if (propertyType(property).find('?') != std::string::npos)
        find(where, "a property's type is reflected");
      if (isAngle(property) && !property.hasMetadata(PhMeta::Unit))
        find(where, "an angle says its unit (PhMeta::Unit, degrees)");
    }
    for (const PhMethodInfo &method : type->getMethods()) {
      const std::string where = at + "." + method.getName() + "()";
      if (!lowerCamel(method.getName()))
        find(where, "a member is named in lowerCamelCase");
      if ((parameters(method) + typeOf(method.getReturnTypeId())).find('?') !=
          std::string::npos)
        find(where, "a method's parameter and return types are reflected");
      for (const PhParameterInfo &param : method.getParameters())
        if (!param.getName().empty() && !lowerCamel(param.getName()))
          find(where + " " + param.getName(),
               "a parameter is named in lowerCamelCase");
    }
  }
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
    for (const PhPropertyInfo &property : type->getProperties()) {
      ++coverage.properties;
      coverage.propertiesDescribed += described(property) ? 1 : 0;
    }
    for (const PhMethodInfo &method : type->getMethods()) {
      if (method.hasMetadata(PhMeta::Internal))
        continue;
      ++coverage.methods;
      coverage.methodsDescribed += described(method) ? 1 : 0;
    }
  }
  return coverage;
}

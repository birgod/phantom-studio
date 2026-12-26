#include "timeline/PhKeyables.hpp"

#include "property/PhReflectedProperties.hpp"
#include <animation/PhAnimationBinding.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/PhComponentCatalog.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <QVariantMap>
#include <algorithm>
#include <map>
#include <set>

namespace PhKeyables {

const PhPropertyInfo *propertyOf(const PhObject &obj, const std::string &name) {
  PhTypeInfo *type = obj.typeInfo();
  return type ? type->resolveProperty(name, nullptr, nullptr) : nullptr;
}

namespace {

std::string typeNameOf(const PhPropertyInfo &property) {
  return property.type() ? property.type()->name() : std::string();
}

// What the numbers of a variable are keyed as; empty for one without any.
std::string keyTypeOf(const PhVariablesResource &variables,
                      const std::string &name) {
  static const std::map<std::string, std::string> types = {
      {"number", "double"},
      {"bool", "bool"},
      {"color", "Color"},
      {"vec2", "Vector2f"},
      {"vec3", "Vector3f"}};
  const auto type = types.find(variables.typeOf(name));
  return type == types.end() ? std::string() : type->second;
}

// A value a graph declares, one member of a property that is an object by name
// (PhMeta::Widget "parameters"), as a key of it goes by.
struct Member {
  std::string name;
  std::string path;     // PhAnimationBinding's
  std::string typeName; // the adapter's
  PhVariant value;      // of that type
};

std::vector<double> numbersOf(const PhVariant &value) {
  if (value.isNumeric())
    return {value.toDouble()};
  if (value.isBool())
    return {value.toBool() ? 1.0 : 0.0};
  std::vector<double> numbers;
  if (const auto list = value.getAs<std::vector<PhVariant>>())
    for (const PhVariant &number : *list)
      numbers.push_back(number.isNumeric() ? number.toDouble() : 0.0);
  return numbers;
}

// `held` is what the property has set of them.
std::vector<Member> membersOf(PhObject &obj, const PhPropertyInfo &property,
                              const PhVariant &held) {
  using Members = std::map<std::string, PhVariant>;
  // PhShaderGraphParameter::type, in the adapters' names.
  static const std::map<std::string, std::string> types = {
      {"float", "float"}, {"float2", "Vector2f"}, {"float3", "Vector3f"},
      {"color", "Color"}, {"bool", "bool"},       {"gradient", "Gradient"}};
  std::vector<Member> out;
  const std::string source = property.meta(PhMeta::WidgetSource);
  if (source.empty() || !propertyOf(obj, source))
    return out;
  const auto declared = obj.getProperty(source).getAs<std::vector<PhVariant>>();
  const auto set = held.getAs<Members>();
  if (!declared)
    return out;
  for (const PhVariant &entry : *declared) {
    const auto fields = entry.getAs<Members>();
    if (!fields || !fields->contains("name") || !fields->contains("type"))
      continue;
    const auto type = types.find(fields->at("type").toString());
    if (type == types.end())
      continue;
    const std::string name = fields->at("name").toString();
    auto *adapter = PhAnimationAdapterRegistry::find(type->second);
    if (!adapter)
      adapter = PhAnimationAdapterRegistry::scalarFallback();
    const bool isWhole = adapter->isWhole();
    const auto read = [&](const PhVariant &value) {
      return isWhole ? adapter->numbersOf(value) : numbersOf(value);
    };
    // What is set, and the graph's own for the numbers that are not.
    std::vector<double> numbers;
    if (const auto own = fields->find("default"); own != fields->end())
      numbers = read(own->second);
    if (set && set->contains(name)) {
      std::vector<double> given = read(set->at(name));
      if (!isWhole && given.size() < numbers.size())
        given.insert(given.end(),
                     numbers.begin() +
                         static_cast<std::ptrdiff_t>(given.size()),
                     numbers.end());
      if (!given.empty())
        numbers = std::move(given);
    }
    if (!isWhole)
      numbers.resize(static_cast<size_t>(adapter->channelCount()));
    out.push_back({name, property.name() + "[" + name + "]", type->second,
                   adapter->compose(numbers)});
  }
  return out;
}

bool holdsMembers(const PhPropertyInfo &property) {
  return property.meta(PhMeta::Widget) == "parameters";
}

// A path has no row in the panel, being edited in the view, and is keyed all
// the same while the object is drawn by it.
bool isKeyedWhole(PhObject &obj, const PhPropertyInfo &property) {
  const auto *adapter = PhAnimationAdapterRegistry::find(typeNameOf(property));
  if (!adapter || !adapter->isWhole())
    return false;
  const std::string when = property.meta(PhMeta::EditorVisibleWhen);
  return when.empty() ||
         obj.getProperty(when) == property.meta(PhMeta::EditorVisibleEquals);
}

} // namespace

QVariantList animatableOf(PhObject *obj) {
  // 32- and 64-bit integers by the names reflection gives them
  // (PhTypeTraits::integerName): int64_t is "long" on every platform.
  static const std::set<std::string> numbers = {
      "float", "double", "int", "unsigned int", "long", "unsigned long"};
  // Numbers whose bits are the value: nothing lies between two of them.
  static const std::set<std::string> masks = {"flags", "layer"};
  QVariantList out;
  std::set<std::string> seen;
  if (!obj || !obj->typeInfo())
    return out;
  if (const auto *variables = dynamic_cast<PhVariablesResource *>(obj)) {
    for (const std::string &name : variables->names()) {
      const std::string typeName = keyTypeOf(*variables, name);
      if (typeName.empty())
        continue;
      QVariantMap m;
      m["path"] = QString::fromStdString("current[" + name + "]");
      m["label"] = QString::fromStdString(name);
      m["typeName"] = QString::fromStdString(typeName);
      m["declaredBy"] = QString::fromStdString(variables->name());
      out.push_back(m);
    }
    return out;
  }
  for (const PhTypeInfo *type : obj->typeInfo()->lineage()) {
    for (const PhPropertyInfo &property : type->properties()) {
      const std::string &name = property.name();
      // A type that declares a base's property again answers for it, also when
      // its answer is that there is nothing to key.
      if (!seen.insert(name).second || masks.contains(name) ||
          property.isReadOnly() ||
          (!property.meta(PhMeta::EditorVisible) &&
           !isKeyedWhole(*obj, property)))
        continue;
      if (holdsMembers(property)) {
        for (const Member &member :
             membersOf(*obj, property, obj->getProperty(name))) {
          QVariantMap m;
          m["path"] = QString::fromStdString(member.path);
          m["label"] = QString::fromStdString(member.name);
          m["typeName"] = QString::fromStdString(member.typeName);
          m["declaredBy"] = QString::fromStdString(type->name());
          out.push_back(m);
        }
        continue;
      }
      const std::string typeName = typeNameOf(property);
      if (!PhAnimationAdapterRegistry::find(typeName) &&
          !numbers.contains(typeName))
        continue;
      QVariantMap m;
      const std::string label = property.meta(PhMeta::Label);
      m["path"] = QString::fromStdString(name);
      m["label"] = label.empty() ? phHumanizeName(QString::fromStdString(name))
                                 : QString::fromStdString(label);
      m["typeName"] = QString::fromStdString(typeName);
      m["declaredBy"] = QString::fromStdString(type->name());
      out.push_back(m);
    }
  }
  // What most keys are for comes first, as the panel's card has it.
  std::ranges::stable_sort(
      out, {},
      [order = phNodeTransformProperties(obj->typeInfo())](const QVariant &m) {
        return std::ranges::find(order,
                                 m.toMap()["path"].toString().toStdString()) -
               order.begin();
      });
  return out;
}

std::optional<std::pair<std::string, PhVariant>>
keyableAt(PhObject &obj, const std::string &path) {
  const PhAnimationBinding binding(path, "");
  if (const auto *variables = dynamic_cast<PhVariablesResource *>(&obj)) {
    const std::string variable(binding.key());
    const std::string typeName = keyTypeOf(*variables, variable);
    return typeName.empty()
               ? std::nullopt
               : std::optional(std::pair(typeName, variables->value(variable)));
  }
  const std::string name(binding.property());
  const PhPropertyInfo *property = propertyOf(obj, name);
  if (!property)
    return std::nullopt;
  if (binding.key().empty())
    return std::pair(typeNameOf(*property), obj.getProperty(name));
  if (holdsMembers(*property))
    for (const Member &member :
         membersOf(obj, *property, obj.getProperty(name)))
      if (member.path == path)
        return std::pair(member.typeName, member.value);
  return std::nullopt;
}
std::vector<Change> changesOf(PhObject &obj, const std::string &property,
                              const PhVariant &before) {
  // "position.x" is keyed as the position.
  const std::string name = property.substr(0, property.find('.'));
  const bool isWhole = name.size() == property.size();
  std::vector<Change> changes;
  for (const QVariant &each : animatableOf(&obj)) {
    const std::string path = each.toMap()["path"].toString().toStdString();
    const PhAnimationBinding binding(path, "");
    if (binding.property() != name)
      continue;
    auto now = keyableAt(obj, path);
    if (!now)
      continue;
    PhVariant was;
    const PhPropertyInfo *info = propertyOf(obj, name);
    if (isWhole && binding.key().empty())
      was = before;
    else if (isWhole && info && holdsMembers(*info))
      for (Member &member : membersOf(obj, *info, before))
        if (member.path == path)
          was = std::move(member.value);
    if (was.isValid() && PhReflectionArchive::valueEquals(was, now->second))
      continue;
    changes.push_back(
        {path, std::move(now->first), std::move(was), std::move(now->second)});
  }
  return changes;
}

} // namespace PhKeyables

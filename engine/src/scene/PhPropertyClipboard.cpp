#include "scene/PhPropertyClipboard.hpp"

#include "asset/PhAssetServer.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeChain.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <charconv>
#include <optional>

namespace {

constexpr const char *kKindKey = "phantomProperties";
constexpr const char *kValuesKey = "values";
constexpr std::string_view kSingleKind = "value";

// References written as ids, which is what a paste resolves.
PhArchiveRefResolver idsOnly() {
  PhArchiveRefResolver r = PhAssetServer::referenceResolver();
  r.resolve = [](const std::string &, PhTypeInfo *) { return PhVariant(); };
  return r;
}

PhPropertyInfo *propertyOf(PhObject &object, const std::string &name,
                           void **owner) {
  PhTypeInfo *type = object.getTypeInfo();
  *owner = &object;
  return type ? type->findProperty(name, *owner, owner) : nullptr;
}

const PhEnumInfo *enumOf(const PhPropertyInfo &property) {
  if (auto *type = property.getType())
    if (auto *info = type->getEnumInfo())
      return info;
  const PhVariant named = property.getMetadata(PhMeta::Enum);
  return named.isString() ? PhTypeRegistry::getEnumInfoByName(named.toString())
                          : nullptr;
}

std::string numberText(double value) {
  char buffer[64];
  auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, value);
  return ec == std::errc{} ? std::string(buffer, end) : std::to_string(value);
}

// How a saved scalar reads as text.
std::optional<std::string> scalarText(const PhArchive &value,
                                      const PhEnumInfo *enumInfo) {
  switch (value.type()) {
  case PhArchive::Type::Bool:
    return value.asBool() ? "true" : "false";
  case PhArchive::Type::Int:
    if (enumInfo)
      return enumInfo->toString(value.asInt());
    return std::to_string(value.asInt());
  case PhArchive::Type::Double:
    return numberText(value.asDouble());
  case PhArchive::Type::String:
    return value.asString();
  default:
    return std::nullopt;
  }
}

std::optional<PhArchive> readCopy(std::string_view text,
                                  std::string_view kind) {
  if (text.empty() || text.find(kKindKey) == std::string_view::npos)
    return std::nullopt;
  bool ok = false;
  PhArchive doc =
      PhArchive::parse(std::string(text), PhArchive::Format::TOML, &ok);
  const PhArchive *named = ok ? doc.find(kKindKey) : nullptr;
  const PhArchive *values = ok ? doc.find(kValuesKey) : nullptr;
  if (!named || named->asString() != kind || !values || !values->isObject())
    return std::nullopt;
  return *values;
}

std::string writeCopy(std::string_view kind, PhArchive values) {
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(std::string(kind));
  doc[kValuesKey] = std::move(values);
  return doc.dump(PhArchive::Format::TOML);
}

// The same tree, whatever order a table's keys came back in (TOML sorts them;
// a save writes them in declaration order).
bool sameTree(const PhArchive &a, const PhArchive &b) {
  if (a.isNumber() && b.isNumber())
    return a.asDouble() == b.asDouble();
  if (a.type() != b.type())
    return false;
  if (a.isObject()) {
    if (a.members().size() != b.members().size())
      return false;
    for (const auto &[key, value] : a.members()) {
      const PhArchive *other = b.find(key);
      if (!other || !sameTree(value, *other))
        return false;
    }
    return true;
  }
  if (a.isArray()) {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (!sameTree(a.elements()[i], b.elements()[i]))
        return false;
    return true;
  }
  return a == b;
}

// `values` read onto a new object of `object`'s type, as a scene file is read;
// then what each one became. A value that did not take is left out.
std::vector<std::pair<std::string, PhVariant>>
readOnto(PhObject &object, const std::vector<PhArchive::Member> &values) {
  std::vector<std::pair<std::string, PhVariant>> out;
  PhTypeInfo *type = object.getTypeInfo();
  auto fresh = phNewObjectOf(type);
  if (!fresh)
    return out;
  PhArchive node = PhArchive::object();
  for (const auto &[name, value] : values)
    node[name] = value;
  const PhArchiveRefResolver refs = PhAssetServer::referenceResolver();
  PhReflectionArchive::load(fresh.get(), type, node, &refs);
  const PhArchiveRefResolver ids = idsOnly();
  const PhArchive taken = PhReflectionArchive::save(fresh.get(), type, &ids);
  for (const auto &[name, value] : values) {
    const PhArchive *now = taken.find(name);
    if (!now || !sameTree(*now, value))
      continue;
    if (PhVariant read = PhPropertyEditSession::read(fresh.get(), name);
        read.isValid())
      out.emplace_back(name, std::move(read));
  }
  return out;
}

} // namespace

std::shared_ptr<PhObject> phNewObjectOf(PhTypeInfo *type) {
  if (!type || type->getConstructorCount() == 0)
    return nullptr;
  PhVariant created = type->create();
  auto object = created.getObjectRef();
  PhTypeInfo *made = PhTypeRegistry::getType(&created.getTypeInfo());
  void *base =
      object && made
          ? PhTypeChain::upcast(made, PhTypeRegistry::getType<PhObject>(),
                                object.get())
          : nullptr;
  if (!base)
    return nullptr;
  return std::shared_ptr<PhObject>(object, static_cast<PhObject *>(base));
}

PhVariant phDefaultPropertyValue(const PhObject &object,
                                 const std::string &name) {
  auto fresh = phNewObjectOf(object.getTypeInfo());
  return fresh ? PhPropertyEditSession::read(fresh.get(), name) : PhVariant();
}

std::string phCopyPropertyValue(PhObject &object, const std::string &name) {
  void *owner = nullptr;
  PhPropertyInfo *property = propertyOf(object, name, &owner);
  if (!property)
    return {};
  const PhArchiveRefResolver ids = idsOnly();
  // Saved the way a scene file holds it, which gives references their ids.
  if (name.find('.') == std::string::npos) {
    const PhArchive saved =
        PhReflectionArchive::save(&object, object.getTypeInfo(), &ids);
    if (const PhArchive *value = saved.find(name)) {
      if (auto text = scalarText(*value, enumOf(*property)))
        return *text;
      PhArchive values = PhArchive::object();
      values[name] = *value;
      return writeCopy(kSingleKind, std::move(values));
    }
  }
  // Not saved (transient, or inside a value): only a plain value says itself.
  const PhVariant value = property->getValue(owner);
  if (value.isBool())
    return value.toBool() ? "true" : "false";
  if (value.isString())
    return value.toString();
  if (value.isNumeric()) {
    if (const PhEnumInfo *enumInfo = enumOf(*property))
      return enumInfo->toString(value.toInteger());
    return numberText(value.toReal());
  }
  return {};
}

PhVariant phPastedPropertyValue(PhObject &object, const std::string &name,
                                std::string_view text) {
  if (auto values = readCopy(text, kSingleKind)) {
    // Whatever row it came from: a position pastes into any vector.
    if (values->members().empty())
      return {};
    auto read = readOnto(
        object, {PhArchive::Member{name, values->members().front().second}});
    return read.empty() ? PhVariant() : std::move(read.front().second);
  }
  // Text says a scalar, an enum's name or a reference's id; a vector or a
  // list is never written from it.
  void *owner = nullptr;
  PhPropertyInfo *property = propertyOf(object, name, &owner);
  if (!property)
    return {};
  const PhVariant current = property->getValue(owner);
  if (!current.isBool() && !current.isNumeric() && !current.isString() &&
      !property->hasMetadata(PhMeta::RefType))
    return {};
  return PhVariant(std::string(text));
}

std::string phCopyProperties(PhObject &object,
                             std::span<const std::string> names,
                             std::string_view kind) {
  const PhArchiveRefResolver ids = idsOnly();
  const PhArchive saved =
      PhReflectionArchive::save(&object, object.getTypeInfo(), &ids);
  PhArchive values = PhArchive::object();
  for (const auto &name : names)
    if (const PhArchive *value = saved.find(name))
      values[name] = *value;
  return values.members().empty() ? std::string()
                                  : writeCopy(kind, std::move(values));
}

bool phIsPropertiesCopy(std::string_view text, std::string_view kind) {
  return readCopy(text, kind).has_value();
}

std::vector<std::pair<std::string, PhVariant>>
phPastedProperties(PhObject &object, std::string_view text,
                   std::string_view kind) {
  auto values = readCopy(text, kind);
  if (!values)
    return {};
  return readOnto(object, values->members());
}

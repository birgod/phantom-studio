#include "reflection/PhVariantCast.hpp"

#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhNumberText.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <stdexcept>

namespace PhVariantCast {
namespace {

// Text that is one integer and nothing else.
template <typename T> std::optional<T> wholeText(const std::string &text) {
  T number = 0;
  const char *end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, number);
  if (error != std::errc() || last != end)
    return std::nullopt;
  return number;
}

// The integer in front of the point. None for a number T cannot hold, NaN
// included.
template <typename T> std::optional<T> truncated(double number) {
  // 2^63 and 2^64, the first double past each type: its largest value is not
  // one a double can spell.
  constexpr double end = std::is_signed_v<T> ? 0x1p63 : 0x1p64;
  const double whole = std::trunc(number);
  if (!(whole >= static_cast<double>(std::numeric_limits<T>::min()) &&
        whole < end))
    return std::nullopt;
  return static_cast<T>(whole);
}

template <typename T> std::optional<T> toWhole(const PhVariant &value) {
  if (value.isBool())
    return value.toBool() ? 1 : 0;
  if (value.isReal())
    return truncated<T>(value.toDouble());
  if (value.isInteger()) {
    if constexpr (std::is_signed_v<T>) {
      if (value.isUInt64() &&
          value.toUInt64() >
              static_cast<uint64_t>(std::numeric_limits<T>::max()))
        return std::nullopt;
    } else if (!value.isUInt64() && value.toInt64() < 0) {
      return std::nullopt;
    }
    return static_cast<T>(value.toInteger());
  }
  if (value.isString()) {
    const std::string text = value.toString();
    if (const auto number = wholeText<T>(text))
      return number;
    if (const auto number = toReal(value))
      return truncated<T>(*number);
  }
  return std::nullopt;
}

void *heldPointer(const PhVariant &value) {
  return value.isRawRef() ? value.rawPtr() : value.objectRef().get();
}

} // namespace

ObjectView toObject(const PhVariant &value, const std::type_info &wanted) {
  void *pointer = heldPointer(value);
  if (!pointer)
    return {};
  if (value.typeInfo() != wanted) {
    const PhTypeInfo *type = PhTypeRegistry::findType(&value.typeInfo());
    const PhTypeInfo *target = PhTypeRegistry::findType(&wanted);
    pointer = type && target ? type->castTo(pointer, target) : nullptr;
  }
  return {pointer, pointer ? value.objectRef() : nullptr};
}

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull() ||
         ((value.isRawRef() || value.isObjectRef()) && !heldPointer(value));
}

std::optional<int64_t> toSigned(const PhVariant &value) {
  return toWhole<int64_t>(value);
}

std::optional<uint64_t> toUnsigned(const PhVariant &value) {
  return toWhole<uint64_t>(value);
}

std::optional<double> toReal(const PhVariant &value) {
  if (value.isNumeric() || value.isBool())
    return value.toDouble();
  if (value.isString()) {
    const std::string text = value.toString();
    double number = 0.0;
    if (!text.empty() && PhNumberText::parseReal(text, number) == text.size())
      return number;
  }
  return std::nullopt;
}

std::optional<int64_t> toEnum(const PhVariant &value,
                              const std::type_info &type) {
  if (value.isNumeric())
    return toSigned(value);
  const PhEnumInfo *info =
      value.isString() ? PhTypeRegistry::findEnumInfo(&type) : nullptr;
  return info ? info->fromString(value.toString()) : std::nullopt;
}

bool fillFields(const std::type_info &type, void *object,
                const std::map<std::string, PhVariant> &fields) {
  PhTypeInfo *info = PhTypeRegistry::findType(&type);
  if (!info || !object)
    return false;
  for (const auto &[name, value] : fields) {
    void *owner = object;
    PhPropertyInfo *property = info->resolveProperty(name, object, &owner);
    if (!property || !property->setValue(owner, value))
      return false;
  }
  return true;
}

std::string describe(const std::type_info &type) {
  if (type == typeid(PhVariant))
    return "anything";
  if (type == typeid(std::string))
    return "string";
  // What a binding hands over, which nobody registers.
  if (type == typeid(std::map<std::string, PhVariant>))
    return "a map";
  if (type == typeid(std::vector<PhVariant>))
    return "a list";
  PhTypeInfo *info = PhTypeRegistry::findType(&type);
  if (const PhContainerInfo *container =
          info && info->isContainer() ? info->containerInfo() : nullptr) {
    const bool keyed = container->type() == PhContainerType::Associative;
    const PhTypeInfo *pointee =
        keyed ? container->valueObjectType() : container->elementObjectType();
    const std::type_info *held =
        keyed ? container->valueTypeId() : container->elementTypeId();
    return std::string(keyed ? "a map of " : "a list of ") +
           (pointee ? pointee->name()
            : held  ? describe(*held)
                    : "unknowns");
  }
  return info ? info->name()
              : PhTypeTraits::reflectedName(PhTypeTraits::nameOf(type));
}

std::string describe(const PhVariant &value) {
  if (!value.isValid())
    return "nothing";
  if (value.isNull())
    return "null";
  return describe(value.typeInfo());
}

void refuse(const PhVariant &value, const std::type_info &wanted) {
  throw std::runtime_error(
      std::format("expected {}, got {}", describe(wanted), describe(value)));
}

} // namespace PhVariantCast

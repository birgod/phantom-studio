#include "reflection/PhEnumInfo.hpp"

#include "reflection/PhTypeInfo.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <ranges>
#include <unordered_map>

namespace {
std::optional<int64_t> numberFrom(std::string_view text) {
  int64_t number = 0;
  const char *end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, number);
  if (error != std::errc() || last != end)
    return std::nullopt;
  return number;
}
} // namespace

struct PhEnumInfo::Impl {
  std::string name;
  const std::type_info *typeInfo = &typeid(std::nullptr_t);
  const std::type_info *underlyingTypeInfo = &typeid(std::nullptr_t);
  bool isFlags = false;
  PhTypeInfo *parentType = nullptr;

  std::vector<PhEnumValueInfo> values;
  std::unordered_map<int64_t, size_t> valueToIndex;
  PhStringMap<int64_t> nameToValue;

  std::string toFlagsString(int64_t flags) const;
  std::optional<int64_t> parseFlagsString(std::string_view str) const;
};

PhEnumInfo::PhEnumInfo(std::string_view name, const std::type_info *typeInfo,
                       const std::type_info *underlyingType)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->typeInfo = typeInfo;
  _impl->underlyingTypeInfo = underlyingType;
}

PhEnumInfo::~PhEnumInfo() = default;

PhEnumInfo::PhEnumInfo(PhEnumInfo &&) noexcept = default;
PhEnumInfo &PhEnumInfo::operator=(PhEnumInfo &&) noexcept = default;

PhEnumValueInfo::PhEnumValueInfo(std::string_view name, int64_t value)
    : _name(name), _value(value) {}

const std::string &PhEnumValueInfo::name() const { return _name; }

int64_t PhEnumValueInfo::value() const { return _value; }

PhEnumValueInfo &PhEnumInfo::addValue(std::string_view name, int64_t value) {
  _impl->values.emplace_back(name, value);
  _impl->valueToIndex[value] = _impl->values.size() - 1;
  _impl->nameToValue[std::string(name)] = value;
  return _impl->values.back();
}

void PhEnumInfo::clearValues() {
  _impl->values.clear();
  _impl->valueToIndex.clear();
  _impl->nameToValue.clear();
}

std::string PhEnumInfo::toString(int64_t value) const {
  if (_impl->isFlags) {
    return _impl->toFlagsString(value);
  }

  auto it = _impl->valueToIndex.find(value);
  if (it != _impl->valueToIndex.end()) {
    return _impl->values[it->second].name();
  }
  return std::to_string(value);
}

std::optional<int64_t> PhEnumInfo::fromString(std::string_view str) const {
  if (_impl->isFlags) {
    return _impl->parseFlagsString(str);
  }

  auto it = _impl->nameToValue.find(str);
  if (it != _impl->nameToValue.end()) {
    return it->second;
  }

  // Then whatever the case. An exact match wins, so a deliberate pair that
  // differs only in case is unaffected.
  const auto equalsIgnoringCase = [](std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
             return std::tolower(static_cast<unsigned char>(x)) ==
                    std::tolower(static_cast<unsigned char>(y));
           });
  };
  for (const auto &[name, value] : _impl->nameToValue) {
    if (equalsIgnoringCase(name, str))
      return value;
  }

  return numberFrom(str);
}

bool PhEnumInfo::isValid(int64_t value) const {
  if (_impl->isFlags) {
    int64_t allFlags = 0;
    for (const auto &ev : _impl->values) {
      allFlags |= ev.value();
    }
    return (value & ~allFlags) == 0;
  }
  return _impl->valueToIndex.contains(value);
}

void PhEnumInfo::setIsFlags(bool isFlags) { _impl->isFlags = isFlags; }
bool PhEnumInfo::isFlags() const { return _impl->isFlags; }

void PhEnumInfo::setParentType(PhTypeInfo *parent) {
  _impl->parentType = parent;
}
PhTypeInfo *PhEnumInfo::parentType() const { return _impl->parentType; }
bool PhEnumInfo::isInnerEnum() const { return _impl->parentType != nullptr; }

const std::string &PhEnumInfo::name() const { return _impl->name; }

const std::type_info &PhEnumInfo::typeInfo() const { return *_impl->typeInfo; }

const std::type_info &PhEnumInfo::underlyingTypeInfo() const {
  return *_impl->underlyingTypeInfo;
}

PhVariant PhEnumInfo::toVariant(int64_t value) const {
  if (*_impl->underlyingTypeInfo == typeid(int)) {
    return PhVariant(static_cast<int>(value));
  }
  return PhVariant(value);
}

std::optional<int64_t> PhEnumInfo::fromVariant(const PhVariant &var) const {
  if (var.isString()) {
    return fromString(var.toString());
  }
  if (!var.isNumeric())
    return std::nullopt;
  return var.toInteger();
}

const std::vector<PhEnumValueInfo> &PhEnumInfo::values() const {
  return _impl->values;
}

std::string PhEnumInfo::Impl::toFlagsString(int64_t flags) const {
  if (flags == 0) {
    auto it = valueToIndex.find(0);
    if (it != valueToIndex.end()) {
      return values[it->second].name();
    }
    return "0";
  }

  std::vector<std::string> names;
  std::vector<std::pair<std::string, int64_t>> sortedValues;

  for (const auto &ev : values) {
    if (ev.value() != 0) {
      sortedValues.push_back({ev.name(), ev.value()});
    }
  }
  std::ranges::sort(sortedValues, [](const auto &a, const auto &b) {
    return std::popcount(static_cast<uint64_t>(a.second)) <
           std::popcount(static_cast<uint64_t>(b.second));
  });

  int64_t remainingFlags = flags;

  for (const auto &[name, value] : sortedValues) {
    if (std::popcount(static_cast<uint64_t>(value)) == 1) {
      if ((remainingFlags & value) == value) {
        names.push_back(name);
        remainingFlags &= ~value;
      }
    }
  }

  if (remainingFlags == 0 && names.empty()) {
    auto it = valueToIndex.find(flags);
    if (it != valueToIndex.end()) {
      return values[it->second].name();
    }
  }

  if (names.empty()) {
    return std::to_string(flags);
  }

  std::string result;
  for (size_t i = 0; i < names.size(); ++i) {
    if (i > 0)
      result += " | ";
    result += names[i];
  }
  return result;
}

std::optional<int64_t>
PhEnumInfo::Impl::parseFlagsString(std::string_view str) const {
  int64_t result = 0;
  while (!str.empty()) {
    auto sep = str.find('|');
    std::string_view token = str.substr(0, sep);
    if (sep != std::string_view::npos)
      str.remove_prefix(sep + 1);
    else
      str = {};

    const auto s = token.find_first_not_of(" \t");
    const auto e = token.find_last_not_of(" \t");
    if (s == std::string_view::npos)
      continue;
    token = token.substr(s, e - s + 1);

    if (auto it = nameToValue.find(token); it != nameToValue.end()) {
      result |= it->second;
    } else if (const auto number = numberFrom(token)) {
      result |= *number;
    } else {
      return std::nullopt;
    }
  }
  return result;
}

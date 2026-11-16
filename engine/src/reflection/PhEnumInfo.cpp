#include "reflection/PhEnumInfo.hpp"

#include "reflection/PhTypeInfo.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <ranges>
#include <unordered_map>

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
  int64_t parseFlagsString(std::string_view str) const;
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

const std::string &PhEnumValueInfo::getName() const { return _name; }

int64_t PhEnumValueInfo::getValue() const { return _value; }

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
    return _impl->values[it->second].getName();
  }
  return std::to_string(value);
}

int64_t PhEnumInfo::fromString(std::string_view str) const {
  if (_impl->isFlags) {
    return _impl->parseFlagsString(str);
  }

  auto it = _impl->nameToValue.find(str);
  if (it != _impl->nameToValue.end()) {
    return it->second;
  }

  // Case-insensitive second pass. Files written by an older build can spell a
  // value differently ("internal" for Internal), and silently reading that as
  // the first enumerator is worse than any ambiguity a case clash could cause
  // -- an asset whose mode is misread stops being saved at all. Exact matches
  // still win, so a deliberate pair of same-spelling-different-case values is
  // unaffected.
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

  try {
    return std::stoll(std::string(str));
  } catch (...) {
    return 0;
  }
}

bool PhEnumInfo::isValid(int64_t value) const {
  if (_impl->isFlags) {
    int64_t allFlags = 0;
    for (const auto &ev : _impl->values) {
      allFlags |= ev.getValue();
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
PhTypeInfo *PhEnumInfo::getParentType() const { return _impl->parentType; }
bool PhEnumInfo::isInnerEnum() const { return _impl->parentType != nullptr; }

const std::string &PhEnumInfo::getName() const { return _impl->name; }

const std::type_info &PhEnumInfo::getTypeInfo() const {
  return *_impl->typeInfo;
}

const std::type_info &PhEnumInfo::getUnderlyingTypeInfo() const {
  return *_impl->underlyingTypeInfo;
}

PhVariant PhEnumInfo::toVariant(int64_t value) const {
  if (*_impl->underlyingTypeInfo == typeid(int)) {
    return PhVariant(static_cast<int>(value));
  }
  return PhVariant(value);
}

int64_t PhEnumInfo::fromVariant(const PhVariant &var) const {
  if (var.isString()) {
    return fromString(var.toString());
  }
  return var.toInteger();
}

const std::vector<PhEnumValueInfo> &PhEnumInfo::getValues() const {
  return _impl->values;
}

std::string PhEnumInfo::Impl::toFlagsString(int64_t flags) const {
  if (flags == 0) {
    auto it = valueToIndex.find(0);
    if (it != valueToIndex.end()) {
      return values[it->second].getName();
    }
    return "0";
  }

  std::vector<std::string> names;
  std::vector<std::pair<std::string, int64_t>> sortedValues;

  for (const auto &ev : values) {
    if (ev.getValue() != 0) {
      sortedValues.push_back({ev.getName(), ev.getValue()});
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
      return values[it->second].getName();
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

int64_t PhEnumInfo::Impl::parseFlagsString(std::string_view str) const {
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
    } else {
      try {
        result |= std::stoll(std::string(token));
      } catch (...) {
      }
    }
  }
  return result;
}

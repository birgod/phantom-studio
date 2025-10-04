#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"
#include <algorithm>
#include <bit>
#include <sstream>
#include <unordered_map>

struct PhEnumInfo::Impl {
  std::string name;
  const std::type_info *typeInfo = &typeid(std::nullptr_t);
  const std::type_info *underlyingTypeInfo = &typeid(std::nullptr_t);
  bool isFlags = false;
  PhTypeInfo *parentType = nullptr;

  struct EnumValue {
    std::string name;
    int64_t value;
  };

  std::vector<EnumValue> values;
  std::unordered_map<int64_t, size_t> valueToIndex;
  std::unordered_map<std::string, int64_t> nameToValue;

  std::string toFlagsString(int64_t flags) const;
  int64_t parseFlagsString(std::string_view str) const;
};

// --- Constructor & Destructor ---
PhEnumInfo::PhEnumInfo(std::string_view name, const std::type_info *typeInfo,
                       const std::type_info *underlyingType)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->typeInfo = typeInfo;
  _impl->underlyingTypeInfo = underlyingType;
}

PhEnumInfo::~PhEnumInfo() = default;

// --- Value Registration ---
void PhEnumInfo::addValue(std::string_view name, int64_t value) {
  _impl->values.push_back({std::string(name), value});
  _impl->valueToIndex[value] = _impl->values.size() - 1;
  _impl->nameToValue[std::string(name)] = value;
}

// --- String Conversion ---
std::string PhEnumInfo::toString(int64_t value) const {
  if (_impl->isFlags) {
    return _impl->toFlagsString(value);
  }

  auto it = _impl->valueToIndex.find(value);
  if (it != _impl->valueToIndex.end()) {
    return _impl->values[it->second].name;
  }
  return std::to_string(value);
}

int64_t PhEnumInfo::fromString(std::string_view str) const {
  if (_impl->isFlags) {
    return _impl->parseFlagsString(str);
  }

  auto it = _impl->nameToValue.find(std::string(str));
  if (it != _impl->nameToValue.end()) {
    return it->second;
  }

  try {
    return std::stoll(std::string(str));
  } catch (...) {
    return 0;
  }
}

// --- Validation ---
bool PhEnumInfo::isValid(int64_t value) const {
  if (_impl->isFlags) {
    int64_t allFlags = 0;
    for (const auto &ev : _impl->values) {
      allFlags |= ev.value;
    }
    return (value & ~allFlags) == 0;
  }
  return _impl->valueToIndex.count(value) > 0;
}

// --- Properties ---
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

// --- PhVariant Integration ---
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

// --- Get All Values ---
std::vector<std::pair<std::string, int64_t>> PhEnumInfo::getValues() const {
  std::vector<std::pair<std::string, int64_t>> result;
  for (const auto &v : _impl->values) {
    result.emplace_back(v.name, v.value);
  }
  return result;
}

// --- Private Helper Functions (unchanged) ---
std::string PhEnumInfo::Impl::toFlagsString(int64_t flags) const {
  if (flags == 0) {
    auto it = valueToIndex.find(0);
    if (it != valueToIndex.end()) {
      return values[it->second].name;
    }
    return "0";
  }

  std::vector<std::string> names;
  std::vector<std::pair<std::string, int64_t>> sortedValues;

  for (const auto &ev : values) {
    if (ev.value != 0) {
      sortedValues.push_back({ev.name, ev.value});
    }
  }
  std::sort(sortedValues.begin(), sortedValues.end(),
            [](const auto &a, const auto &b) {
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
      return values[it->second].name;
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
  std::string s(str);
  int64_t result = 0;

  std::istringstream iss(s);
  std::string token;

  while (std::getline(iss, token, '|')) {
    size_t start = token.find_first_not_of(" \t");
    size_t end = token.find_last_not_of(" \t");
    if (start != std::string::npos) {
      token = token.substr(start, end - start + 1);
    }

    auto it = nameToValue.find(token);
    if (it != nameToValue.end()) {
      result |= it->second;
    } else {
      try {
        result |= std::stoll(token);
      } catch (...) {
      }
    }
  }

  return result;
}

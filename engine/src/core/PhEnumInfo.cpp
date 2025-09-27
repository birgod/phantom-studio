#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"
#include <algorithm>
#include <bit>
#include <sstream>
#include <unordered_map>

struct PhEnumInfo::Impl {
  std::string name;
  std::type_index typeIndex = typeid(std::nullptr_t);
  std::type_index underlyingTypeIndex = typeid(std::nullptr_t);
  bool isFlags = false;
  PhTypeInfo *parentType = nullptr;

  struct EnumValue {
    std::string name;
    int64_t value;
  };

  std::vector<EnumValue> values;
  std::unordered_map<int64_t, size_t> valueToIndex;
  std::unordered_map<std::string, int64_t> nameToValue;

  // Helper functions
  std::string toFlagsString(int64_t flags) const;
  int64_t parseFlagsString(std::string_view str) const;
};

// --- Constructor & Destructor ---
PhEnumInfo::PhEnumInfo(std::string_view name, std::type_index typeIndex,
                       std::type_index underlyingType)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->typeIndex = typeIndex;
  _impl->underlyingTypeIndex = underlyingType;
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

  // Try numeric parsing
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

std::type_index PhEnumInfo::getTypeIndex() const { return _impl->typeIndex; }

std::type_index PhEnumInfo::getUnderlyingTypeIndex() const {
  return _impl->underlyingTypeIndex;
}

// --- PhVariant Integration ---
PhVariant PhEnumInfo::toVariant(int64_t value) const {
  if (_impl->underlyingTypeIndex == typeid(int)) {
    return PhVariant(static_cast<int>(value));
  }
  return PhVariant(value);
}

int64_t PhEnumInfo::fromVariant(const PhVariant &var) const {
  if (var.isInt()) {
    return var.toInt();
  } else if (var.isInt64()) {
    return var.toInt64();
  } else if (var.isString()) {
    return fromString(var.toString());
  }
  return 0;
}

// --- Get All Values ---
std::vector<std::pair<std::string, int64_t>> PhEnumInfo::getValues() const {
  std::vector<std::pair<std::string, int64_t>> result;
  for (const auto &v : _impl->values) {
    result.emplace_back(v.name, v.value);
  }
  return result;
}

// --- Private Helper Functions Implementation ---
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

  // Collect and sort values by bit count (single bits first)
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

  // Only add individual flags (not combinations)
  for (const auto &[name, value] : sortedValues) {
    // Skip if this is a combination of other flags
    if (std::popcount(static_cast<uint64_t>(value)) == 1) { // Single bit flag
      if ((remainingFlags & value) == value) {
        names.push_back(name);
        remainingFlags &= ~value;
      }
    }
  }

  // If there are remaining bits, check for exact match with combined flags
  if (remainingFlags == 0 && names.empty()) {
    // Check for exact match with a named combination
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
    // Trim whitespace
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

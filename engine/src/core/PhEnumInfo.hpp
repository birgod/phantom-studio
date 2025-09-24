#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <sstream>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>
#include <bit>

class PhTypeInfo;

class PH_API PhEnumInfo {
private:
  std::string _name;
  std::type_index _typeIndex;
  std::type_index _underlyingTypeIndex;
  bool _isFlags = false;
  PhTypeInfo *_parentType = nullptr;

  struct EnumValue {
    std::string name;
    int64_t value;
  };

  std::vector<EnumValue> _values;
  std::unordered_map<int64_t, size_t> _valueToIndex;
  std::unordered_map<std::string, int64_t> _nameToValue;

public:
  PhEnumInfo(std::string_view name, std::type_index typeIndex,
             std::type_index underlyingType)
      : _name(name), _typeIndex(typeIndex),
        _underlyingTypeIndex(underlyingType) {}

  // Value registration
  void addValue(std::string_view name, int64_t value) {
    _values.push_back({std::string(name), value});
    _valueToIndex[value] = _values.size() - 1;
    _nameToValue[std::string(name)] = value;
  }

  // String conversion
  std::string toString(int64_t value) const {
    if (_isFlags) {
      return toFlagsString(value);
    }

    auto it = _valueToIndex.find(value);
    if (it != _valueToIndex.end()) {
      return _values[it->second].name;
    }
    return std::to_string(value);
  }

  int64_t fromString(std::string_view str) const {
    if (_isFlags) {
      return parseFlagsString(str);
    }

    auto it = _nameToValue.find(std::string(str));
    if (it != _nameToValue.end()) {
      return it->second;
    }

    // Try numeric parsing
    try {
      return std::stoll(std::string(str));
    } catch (...) {
      return 0;
    }
  }

  // Validation
  bool isValid(int64_t value) const {
    if (_isFlags) {
      int64_t allFlags = 0;
      for (const auto &ev : _values) {
        allFlags |= ev.value;
      }
      return (value & ~allFlags) == 0;
    }
    return _valueToIndex.count(value) > 0;
  }

  // Properties
  void setIsFlags(bool isFlags) { _isFlags = isFlags; }
  bool isFlags() const { return _isFlags; }

  void setParentType(PhTypeInfo *parent) { _parentType = parent; }
  PhTypeInfo *getParentType() const { return _parentType; }
  bool isInnerEnum() const { return _parentType != nullptr; }

  const std::string &getName() const { return _name; }
  std::type_index getTypeIndex() const { return _typeIndex; }
  std::type_index getUnderlyingTypeIndex() const {
    return _underlyingTypeIndex;
  }

  std::string getFullName() const;

  // PhVariant integration
  PhVariant toVariant(int64_t value) const {
    if (_underlyingTypeIndex == typeid(int)) {
      return PhVariant(static_cast<int>(value));
    }
    return PhVariant(value);
  }

  int64_t fromVariant(const PhVariant &var) const {
    if (var.isInt()) {
      return var.toInt();
    } else if (var.isInt64()) {
      return var.toInt64();
    } else if (var.isString()) {
      return fromString(var.toString());
    }
    return 0;
  }

  // Get all values
  std::vector<std::pair<std::string, int64_t>> getValues() const {
    std::vector<std::pair<std::string, int64_t>> result;
    for (const auto &v : _values) {
      result.emplace_back(v.name, v.value);
    }
    return result;
  }

private:
  std::string toFlagsString(int64_t flags) const {
    if (flags == 0) {
      auto it = _valueToIndex.find(0);
      if (it != _valueToIndex.end()) {
        return _values[it->second].name;
      }
      return "0";
    }

    std::vector<std::string> names;
    std::vector<std::pair<std::string, int64_t>> sortedValues;

    // Collect and sort values by bit count (single bits first)
    for (const auto &ev : _values) {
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
      auto it = _valueToIndex.find(flags);
      if (it != _valueToIndex.end()) {
        return _values[it->second].name;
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

  int64_t parseFlagsString(std::string_view str) const {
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

      auto it = _nameToValue.find(token);
      if (it != _nameToValue.end()) {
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
};

#pragma once

#include "PhApi.hpp"
#include <string>

class PhTypeInfo;

class PH_API PhSerializer {
public:
  enum class Format { TOML, JSON, YAML };

  // Serialize reflected object to string (TOML or JSON)
  static std::string serializeToString(void *obj, PhTypeInfo *typeInfo,
                                       Format format = Format::TOML);

  // Save to file (format inferred from extension if not specified)
  static bool saveToFile(void *obj, PhTypeInfo *typeInfo,
                         const std::string &path,
                         Format format = Format::TOML);

  // Deserialize from string into existing object
  static bool deserializeFromString(void *obj, PhTypeInfo *typeInfo,
                                    const std::string &data,
                                    Format format = Format::TOML);

  // Load from file (format inferred from extension if not specified)
  static bool loadFromFile(void *obj, PhTypeInfo *typeInfo,
                           const std::string &path,
                           Format format = Format::TOML);

  // Infer format from file path extension (.toml → TOML, .json → JSON)
  static Format inferFormat(const std::string &path);
};
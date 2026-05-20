#pragma once

#include <PhApi.hpp>
#include <string>

struct PH_API PhAsset {
  std::string id;
  std::string typeName;
  std::string mode;   // "reference" | "copy"
  std::string source; // absolute path to the actual data file
  std::string originalName;

  bool isValid() const { return !id.empty() && !source.empty(); }

  static PhAsset load(const std::string &assetPath);
  bool save(const std::string &assetPath) const;

  static std::string generateId();
};

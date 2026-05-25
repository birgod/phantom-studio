#pragma once

#include "PhApi.hpp"
#include <string>

class PhScene2d;
class PhAssetServer;

class PH_API PhScene2dSerializer {
public:
  static std::string serializeToYaml(const PhScene2d &scene);

  static bool deserializeFromYaml(PhScene2d &scene, const std::string &yaml,
                                  PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene2d &scene, const std::string &path);
  static bool loadFromFile(PhScene2d &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};

#pragma once

#include "PhApi.hpp"
#include <string>

class PhScene3d;
class PhResourceServer;
class PhAssetServer;

class PH_API PhSceneSerializer {
public:
  static std::string serializeToYaml(const PhScene3d &scene);

  static bool deserializeFromYaml(PhScene3d &scene, const std::string &yaml,
                                  PhResourceServer *rs = nullptr,
                                  PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);
};

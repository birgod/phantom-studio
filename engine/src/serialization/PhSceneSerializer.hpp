#pragma once

#include "PhApi.hpp"
#include <string>

class PhScene3d;
class PhResourceServer;
class PhAssetServer;

class PH_API PhSceneSerializer {
public:
  static std::string serializeToJson(const PhScene3d &scene);

  // Deserialize into an existing scene. AssetServer is used to resolve
  // model UUIDs to their source file paths for loading.
  static bool deserializeFromJson(PhScene3d &scene, const std::string &json,
                                  PhResourceServer *rs = nullptr,
                                  PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);
};

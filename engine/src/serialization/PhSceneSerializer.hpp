#pragma once

#include "PhApi.hpp"
#include <string>

class PhScene3d;
class PhResourceServer;

/**
 * @brief Serializer for PhScene3d node hierarchies.
 *
 * Saves/loads the complete node hierarchy including transforms and component
 * properties. Resource references (model/material) are stored as "res://" paths.
 *
 * Format: JSON (human-readable, hierarchy-friendly)
 */
class PH_API PhSceneSerializer {
public:
  // Serialize the scene (name, clear/ambient color, full node tree)
  static std::string serializeToJson(const PhScene3d &scene);

  // Deserialize into an existing scene (clears existing root children first).
  // Pass a ResourceServer to enable automatic resource loading from paths.
  static bool deserializeFromJson(PhScene3d &scene, const std::string &json,
                                  PhResourceServer *rs = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr);
};

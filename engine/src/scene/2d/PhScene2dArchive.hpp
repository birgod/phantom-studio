#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <memory>
#include <string>

class PhAssetServer;
class PhComponent2d;
class PhNode2d;
class PhScene2d;

// 2D scenes and node subtrees on disk and in memory, through the shared node
// archive (PhSceneNodeArchive): reflection carries every value.
class PH_API PhScene2dArchive {
public:
  // Keeps the stored ids (the subtree is the only copy).
  static PhArchive saveNode(const PhNode2d &node);
  static std::unique_ptr<PhNode2d> createNode(const PhArchive &node);
  // Under fresh ids (the original may still be in the scene: duplicate,
  // paste, a prefab dropped in).
  static std::unique_ptr<PhNode2d> instantiateNode(const PhArchive &node);
  static PhArchive saveComponent(const PhComponent2d &component);
  static std::shared_ptr<PhComponent2d>
  instantiateComponent(const PhArchive &component);

  static bool savePrefab(const PhNode2d &node, const std::string &path);
  static std::unique_ptr<PhNode2d> instantiatePrefab(const std::string &path);

  static PhArchive saveScene(const PhScene2d &scene,
                             PhArchiveRefTable *refsOut = nullptr);
  static bool loadScene(PhScene2d &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);
  // In place, keeping every object still there: how a play session returns
  // the scene to its baseline.
  static bool restoreScene(PhScene2d &scene, const PhArchive &node,
                           const PhArchiveRefTable *refsIn = nullptr);
  static bool saveToFile(const PhScene2d &scene, const std::string &path);
  static bool loadFromFile(PhScene2d &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};

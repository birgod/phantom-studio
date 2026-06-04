#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <string>

class PhScene3d;
class PhNode3d;
class PhResourceServer;
class PhAssetServer;
class PhMeshRendererComponent3d;
class PhSceneContainer3d;

// Reflection-driven (de)serialization of 3D scenes. All per-type data flows
// through reflection; only the node-graph structure (transform / components /
// children) is walked explicitly here. The node-subtree form is the prefab
// unit: saveNode/createNode round-trip any node and its descendants.
class PH_API PhScene3dArchive {
public:
  static PhArchive saveNode(const PhNode3d &node);
  static PhNode3d *createNode(const PhArchive &node);

  // Prefab file I/O: a prefab is just a node subtree on disk.
  static bool savePrefab(const PhNode3d &node, const std::string &path);
  static PhNode3d *loadPrefab(const std::string &path);

  // Assign an imported container's renderable (merged mesh + materials) to a
  // mesh renderer, tagging them with sub-asset reference ids so the scene
  // round-trips through references rather than the container object.
  static void applyContainer(PhMeshRendererComponent3d &renderer,
                             const PhSceneContainer3d &container,
                             const std::string &ownerId);

  // Bake an imported container into a prefab node archive whose components
  // reference the container's sub-assets by id.
  static PhArchive bakeContainer(const PhSceneContainer3d &container,
                                 const std::string &ownerId);

  static PhArchive saveScene(const PhScene3d &scene);
  static bool loadScene(PhScene3d &scene, const PhArchive &node,
                        PhResourceServer *rs = nullptr,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);
};

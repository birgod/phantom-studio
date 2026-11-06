#pragma once

#include "PhApi.hpp"
#include "PhArchive.hpp"
#include <memory>
#include <string>

class PhScene2d;
class PhNode2d;
class PhComponent2d;
class PhAssetServer;

// Reflection-driven (de)serialization of 2D scenes. Mirrors PhScene3dArchive:
// per-type data via reflection, node-graph structure walked explicitly, and
// the node-subtree form doubles as the prefab unit.
class PH_API PhScene2dArchive {
public:
  // Restores the archive as-is, keeping the stored object ids. Use when the
  // subtree is the only copy (loading a scene).
  static PhArchive saveNode(const PhNode2d &node);
  static std::unique_ptr<PhNode2d> createNode(const PhArchive &node);

  // Restores the archive under fresh object ids (see PhSceneIdRemap). Use when
  // the original may still be in the scene: prefab drops, duplicate, paste.
  static std::unique_ptr<PhNode2d> instantiateNode(const PhArchive &node);

  // One component on its own (see PhScene3dArchive::saveComponent).
  static PhArchive saveComponent(const PhComponent2d &component);
  static std::shared_ptr<PhComponent2d>
  instantiateComponent(const PhArchive &component);

  // Prefab file I/O: a prefab is just a node subtree on disk.
  static bool savePrefab(const PhNode2d &node, const std::string &path);
  static std::unique_ptr<PhNode2d> instantiatePrefab(const std::string &path);

  static PhArchive saveScene(const PhScene2d &scene);
  static bool loadScene(PhScene2d &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene2d &scene, const std::string &path);
  // Fresh-id variants for throwaway copies that coexist with the original
  // (thumbnail / preview renders). See PhScene3dArchive::instantiateScene.
  static bool instantiateScene(PhScene2d &scene, const PhArchive &node,
                               PhAssetServer *as = nullptr);
  static bool instantiateSceneFromFile(PhScene2d &scene,
                                       const std::string &path,
                                       PhAssetServer *as = nullptr);

  static bool loadFromFile(PhScene2d &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};

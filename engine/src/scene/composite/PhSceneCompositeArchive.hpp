#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <string>

class PhSceneComposite;
class PhLayer;
class PhLayerComponent;
class PhAssetServer;

// Reflection-driven (de)serialization of 2D scenes. Mirrors PhScene3dArchive:
// per-type data via reflection, node-graph structure walked explicitly, and
// the node-subtree form doubles as the prefab unit.
class PH_API PhSceneCompositeArchive {
public:
  // Restores the archive as-is, keeping the stored object ids. Use when the
  // subtree is the only copy (loading a scene).
  static PhArchive saveLayer(const PhLayer &node);
  static std::unique_ptr<PhLayer> createLayer(const PhArchive &node);

  // Restores the archive under fresh object ids (see PhSceneIdRemap). Use when
  // the original may still be in the scene: prefab drops, duplicate, paste.
  static std::unique_ptr<PhLayer> instantiateLayer(const PhArchive &node);

  // One component on its own (see PhScene3dArchive::saveComponent).
  static PhArchive saveComponent(const PhLayerComponent &component);
  static std::shared_ptr<PhLayerComponent>
  instantiateComponent(const PhArchive &component);

  // Prefab file I/O: a prefab is just a node subtree on disk.
  static bool savePrefab(const PhLayer &node, const std::string &path);
  static std::unique_ptr<PhLayer> instantiatePrefab(const std::string &path);

  static PhArchive saveScene(const PhSceneComposite &scene);
  static bool loadScene(PhSceneComposite &scene, const PhArchive &node,
                        PhAssetServer *as = nullptr);

  static bool saveToFile(const PhSceneComposite &scene,
                         const std::string &path);
  // Fresh-id variants for throwaway copies that coexist with the original
  // (thumbnail / preview renders). See PhScene3dArchive::instantiateScene.
  static bool instantiateScene(PhSceneComposite &scene, const PhArchive &node,
                               PhAssetServer *as = nullptr);
  static bool instantiateSceneFromFile(PhSceneComposite &scene,
                                       const std::string &path,
                                       PhAssetServer *as = nullptr);

  static bool loadFromFile(PhSceneComposite &scene, const std::string &path,
                           PhAssetServer *as = nullptr);
};

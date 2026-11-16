#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <memory>
#include <string>

class PhScene3d;
class PhNode3d;
class PhComponent3d;
class PhResourceServer;
class PhAssetServer;
class PhSceneContainer3dResource;

// Reflection-driven (de)serialization of 3D scenes. All per-type data flows
// through reflection; only the node-graph structure (transform / components /
// children) is walked explicitly here. The node-subtree form is the prefab
// unit: saveNode/createNode round-trip any node and its descendants.
class PH_API PhScene3dArchive {
public:
  // Restores the archive as-is, keeping the stored object ids. Use when the
  // subtree is the only copy (loading a scene).
  static PhArchive saveNode(const PhNode3d &node);
  static std::unique_ptr<PhNode3d> createNode(const PhArchive &node);

  // Restores the archive under fresh object ids (see PhSceneIdRemap). Use when
  // the original may still be in the scene: prefab drops, duplicate, paste.
  static std::unique_ptr<PhNode3d> instantiateNode(const PhArchive &node);

  // One component on its own, as a node's list holds it: the unit Copy
  // Component carries. instantiateComponent gives it a fresh id; null when the
  // archive names no 3D component type this build knows.
  static PhArchive saveComponent(const PhComponent3d &component);
  static std::shared_ptr<PhComponent3d>
  instantiateComponent(const PhArchive &component);

  // Prefab file I/O: a prefab is just a node subtree on disk.
  static bool savePrefab(const PhNode3d &node, const std::string &path);
  static std::unique_ptr<PhNode3d> instantiatePrefab(const std::string &path);

  // Instantiate an imported container's node graph as a PhNode3d hierarchy.
  // Each primitive becomes a node with a PhMeshRendererComponent3d that
  // references the container's published sub-resources (mesh + material).
  // The container must already be published (PhAssetServer::openAsset) so its
  // sub-resources carry stable global ids that round-trip on save.
  static std::unique_ptr<PhNode3d>
  instantiateContainer(const PhSceneContainer3dResource &container);

  // refsOut, when given, collects the live objects behind every reference
  // written. Pass it back to restoreScene to reconnect in-memory-only
  // resources, which id lookup through the servers cannot find.
  static PhArchive saveScene(const PhScene3d &scene,
                             PhArchiveRefTable *refsOut = nullptr);
  static bool loadScene(PhScene3d &scene, const PhArchive &node,
                        PhResourceServer *rs = nullptr,
                        PhAssetServer *as = nullptr);

  // Same, but under fresh object ids (see PhSceneIdRemap), mirroring
  // createNode/instantiateNode. Use for throwaway copies that coexist with the
  // original -- thumbnail and preview renders -- so they never claim the live
  // scene's ids in the object registry.
  static bool instantiateScene(PhScene3d &scene, const PhArchive &node,
                               PhResourceServer *rs = nullptr,
                               PhAssetServer *as = nullptr);
  static bool instantiateSceneFromFile(PhScene3d &scene,
                                       const std::string &path,
                                       PhResourceServer *rs = nullptr,
                                       PhAssetServer *as = nullptr);

  // Applies the archive onto the live scene in place: nodes and components
  // whose ids match are updated, missing ones are created, extras are removed.
  // Object identity survives, so editor selection, PhRef and attached editor
  // state stay valid. Non-serializable nodes and editor-only components are
  // left untouched (they are absent from the archive by construction). This is
  // how a play session returns the scene to its pre-play baseline.
  static bool restoreScene(PhScene3d &scene, const PhArchive &node,
                           const PhArchiveRefTable *refsIn = nullptr,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);

  static bool saveToFile(const PhScene3d &scene, const std::string &path);
  static bool loadFromFile(PhScene3d &scene, const std::string &path,
                           PhResourceServer *rs = nullptr,
                           PhAssetServer *as = nullptr);
};

#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include "PhTypeHandlerRegistry.hpp"
#include "PhVector.hpp"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class PhNode3d;
class PhNode2d;
class PhResource;
class PhAssetServer;
class PhResourceServer;

// A source-agnostic drag payload. Every draggable thing in the editor (asset
// row, scene object, reference slot) encodes itself as one of these; drop
// targets hand it back here to be turned into a node or resolved to a resource.
//
//   kind=Asset  : path-backed asset (optionally a "#fragment" sub-selection).
//   kind=Object : a live resource/object referenced by id.
struct PhDropPayload {
  enum class Kind { Asset, Object };
  Kind kind = Kind::Asset;
  std::string typeName; // reflected type (dispatch key)
  std::string path;     // Asset: asset path
  // Data file behind an asset-backed drop, resolved from its source. Set for
  // whole-file importers, which need the file while `path` still identifies the
  // asset (and so its published subresources). Empty when `path` is the file.
  std::string sourcePath;
  std::string fragment; // optional sub-asset selector, e.g. "mesh:<id>"
  std::string objectId; // Object: resource/object id
};

// Bridge sitting above the asset and scene layers: turns a drop payload into a
// scene node (or a resource for a reference slot). The "what an asset becomes"
// mapping lives here in one place, keyed by reflected type and extensible by
// plugins via register3d/register2d (cf. Unreal's UActorFactory). Built-in
// handlers cover the engine's own resource types.
class PH_API PhAssetInstancer : public PhSubsystem {
public:
  using Node3dFactory =
      std::function<PhNode3d *(const PhDropPayload &, PhAssetInstancer &)>;
  using Node2dFactory =
      std::function<PhNode2d *(const PhDropPayload &, PhAssetInstancer &)>;

  bool initialize() override;
  void finalize() override;

  // Produce a node from a payload; the caller takes ownership. Returns null
  // when no handler accepts the payload in that scene kind.
  PhNode3d *instantiate3d(const PhDropPayload &payload);
  PhNode2d *instantiate2d(const PhDropPayload &payload,
                          const PhVector2f *position = nullptr);

  // Resolve a payload to a loaded resource (for reference-slot drops). Type
  // compatibility is the caller's concern.
  std::shared_ptr<PhResource> resolveResource(const PhDropPayload &payload);

  // Extension points: register a factory for a reflected type. Lookups walk the
  // payload type's base classes, so registering a base type covers subclasses.
  void register3d(const std::string &typeName, Node3dFactory factory);
  void register2d(const std::string &typeName, Node2dFactory factory);

  // Register a 3D importer keyed by a lowercase file extension (no dot, e.g.
  // "xml", "mjcf"). Plugins use this to turn a whole file into a scene subtree
  // (e.g. a MuJoCo MJCF -> nodes with physics + mesh components). The importer
  // reads payload.sourcePath for the file and keeps payload.path to resolve the
  // owning asset. Takes precedence over the built-in container handling.
  void registerFileImporter3d(const std::string &extension,
                              Node3dFactory importer);
  void unregisterFileImporter3d(const std::string &extension);
  // True if a plugin registered a 3D importer for this file extension
  // (case-insensitive, no dot). Lets the editor treat such files as importable.
  bool hasFileImporter3d(const std::string &extension) const;

  // Servers used by handlers; resolved from the engine when not set explicitly.
  PhAssetServer *assetServer() const;
  PhResourceServer *resourceServer() const;

private:
  // Nearest factory in the payload type's base-class chain.
  Node3dFactory lookup3d(const std::string &typeName) const;
  Node2dFactory lookup2d(const std::string &typeName) const;

  PhTypeHandlerRegistry<Node3dFactory> _factories3d;
  PhTypeHandlerRegistry<Node2dFactory> _factories2d;
  // Keyed by file extension, not by type: resolved directly, no chain walk.
  std::unordered_map<std::string, Node3dFactory> _fileImporters3d;
};

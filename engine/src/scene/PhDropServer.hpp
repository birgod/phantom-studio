#pragma once

#include "core/PhSubsystem.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class PhNode3d;
class PhLayer;
class PhNodeComponent;
class PhGraphNode;
class PhSceneNode;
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

// Where a payload is being dropped. Adding a destination is adding an enum
// value plus a handler -- no new public method, which is why the graph scene
// fits without growing the API.
// Component lands *on an existing node* rather than making a new one:
// dropping a script onto a node is how a script class becomes a component.
enum class PhDropTarget {
  Scene3d,
  SceneComposite,
  Scene2d,
  SceneGraph,
  PropertySlot,
  Component
};

// Destination detail. Only the fields its target uses are read.
struct PhDropSlot {
  // PropertySlot: reflected type the slot accepts. A payload resolving to
  // something else is rejected.
  std::string acceptedTypeName;
  // Component: the component base the node takes (its PhMeta::ComponentBase,
  // "Component3d"), which the script's object is made as.
  std::string componentBase;
  // Component: which class in a multi-class script to
  // attach. Empty means the script's only class, and a drop of a script with
  // several is rejected rather than guessed at -- the editor asks first.
  std::string scriptClassName;
  // SceneComposite: where the drop landed, in world space.
  bool hasPosition = false;
  PhVector2f position{};
};

// What a drop produced. Exactly one field is filled, matching the target.
// Ownership is explicit: scene nodes come out owned, so a caller cannot leak
// one by dropping it on the floor.
struct PH_API PhDropOutcome {
  std::unique_ptr<PhNode3d> node3d;
  std::unique_ptr<PhLayer> node2d;
  std::shared_ptr<PhGraphNode> graphNode;
  // Scene2d: a node of the 2D scene (a texture becomes a sprite).
  std::unique_ptr<PhSceneNode> node;
  std::shared_ptr<PhResource> resource;
  // Components come out shared: that is how nodes take ownership of them.
  std::shared_ptr<PhNodeComponent> component;

  PhDropOutcome();
  PhDropOutcome(PhDropOutcome &&) noexcept;
  PhDropOutcome &operator=(PhDropOutcome &&) noexcept;
  ~PhDropOutcome();

  explicit operator bool() const {
    return node3d || node2d || graphNode || resource || component || node;
  }
};

// The one place that answers "can this be dropped here?" and "what does it
// become?". Every drop target in the editor -- scene views, the outliner, a
// reference slot, the object picker -- goes through it, so the rules cannot
// drift apart between a drag-and-drop and a dialog pick.
//
// Extension points are keyed by reflected type and resolved through
// PhTypeChain, so registering a base type covers its subclasses (cf. Unreal's
// UActorFactory). Built-in handlers cover the engine's own resource types.
class PH_API PhDropServer : public PhSubsystem {
public:
  using Node3dFactory = std::function<std::unique_ptr<PhNode3d>(
      const PhDropPayload &, PhDropServer &)>;
  using LayerFactory = std::function<std::unique_ptr<PhLayer>(
      const PhDropPayload &, PhDropServer &)>;
  using GraphNodeFactory = std::function<std::shared_ptr<PhGraphNode>(
      const PhDropPayload &, PhDropServer &)>;

  PhDropServer();
  ~PhDropServer() override;

  bool initialize() override;
  void finalize() override;

  // Cheap "would this drop do anything?" check, for drop-target feedback. The
  // scene targets test the discriminators a handler would use; PropertySlot
  // does a real type check. resolve() stays authoritative -- a true here is a
  // promise that the drop is meaningful, not that it cannot fail.
  bool canAccept(PhDropTarget target, const PhDropPayload &payload,
                 const PhDropSlot &slot = {}) const;

  // Turn the payload into whatever the target needs. Empty outcome when
  // nothing accepts it.
  PhDropOutcome resolve(PhDropTarget target, const PhDropPayload &payload,
                        const PhDropSlot &slot = {});

  // Resolve a payload to a loaded resource, ignoring slot type compatibility.
  std::shared_ptr<PhResource> resolveResource(const PhDropPayload &payload);

  // Extension points: register a factory for a reflected type.
  void register3d(const std::string &typeName, Node3dFactory factory);
  void register2d(const std::string &typeName, LayerFactory factory);
  void registerGraph(const std::string &typeName, GraphNodeFactory factory);

  // Register a 3D importer keyed by a lowercase file extension (no dot, e.g.
  // "xml", "mjcf"). Plugins use this to turn a whole file into a scene subtree
  // (e.g. a MuJoCo MJCF -> nodes with physics + mesh components). The importer
  // reads payload.sourcePath for the file and keeps payload.path to resolve the
  // owning asset. Takes precedence over the built-in container handling.
  //
  // This is the drop-time counterpart of PhAssetImporter, which turns a file
  // into assets at import time; a format may want either, or both.
  void registerFileImporter3d(const std::string &extension,
                              Node3dFactory importer);
  void unregisterFileImporter3d(const std::string &extension);
  // True if a plugin registered a 3D importer for this file extension
  // (case-insensitive, no dot). Lets the editor treat such files as importable.
  bool hasFileImporter3d(const std::string &extension) const;
  // Run that importer on a bare file, with no asset behind it: the subtree
  // keeps its resources to itself and nothing is published. Null when no
  // importer claims the extension or it declines the file. Previews use this,
  // so they show what a drop would make.
  std::unique_ptr<PhNode3d> importFile3d(const std::string &filePath);

  // Servers used by handlers; resolved from the engine when not set explicitly.
  PhAssetServer *assetServer() const;
  PhResourceServer *resourceServer() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

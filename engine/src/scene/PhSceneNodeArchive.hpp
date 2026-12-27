#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <functional>
#include <memory>

class PhAssetServer;
class PhComponent;
class PhResourceServer;
class PhScene;
class PhSceneNode;
class PhTypeInfo;

// Saving and restoring trees of nodes, whatever their kind. Every value goes
// through reflection; only the tree itself -- components, children -- is
// walked here. A kind's archive (PhScene3dArchive, PhSceneCompositeArchive,
// PhScene2dArchive) says which kind of node to make and adds what only it
// knows.
//
// A node is saved as its reflected values, "components" (each one's own) and
// "children". Editor-only components and NotSerializable nodes are left out.
// Of a model used as one part "parts" has what is another in it than in its
// file (PhPartHolder::saveParts); a node that is one of those parts is saved
// whole, as one of its own.
namespace PhSceneNodeArchive {

// An empty node of the kind being read.
using NodeFactory = std::function<std::unique_ptr<PhSceneNode>()>;

// Object references <-> stable ids through the resource and asset servers.
// `capture` records every reference written (an in-process round trip
// reconnects through it); `lookup` is consulted before the servers when
// reading.
PH_API PhArchiveRefResolver resolver(PhResourceServer *rs = nullptr,
                                     PhAssetServer *as = nullptr,
                                     PhArchiveRefTable *capture = nullptr,
                                     const PhArchiveRefTable *lookup = nullptr);

PH_API PhArchive saveNode(const PhSceneNode &node,
                          const PhArchiveRefResolver &refs);
// The same for one that is to be used under other ids -- a copy, a prefab: what
// in it names a part of a model in it then names that of the copy's
// (PhIdRemap::kMadeIds).
PH_API PhArchive saveForCopy(const PhSceneNode &node,
                             const PhArchiveRefResolver &refs);
// The node `node` describes, with its components and children, under the
// ids it stores. Call refs.runDeferred() once everything is built.
PH_API std::unique_ptr<PhSceneNode> createNode(const PhArchive &node,
                                               const PhArchiveRefResolver &refs,
                                               const NodeFactory &make);
// Applies `archive` onto the node in place, and `children` onto the
// serializable children of `parent`:
// nodes and components whose ids match are updated, missing ones are created,
// extras are removed. Object identity survives, so selection, PhRef and
// editor state stay valid. Sibling order is not restored: only the editor
// reorders siblings, and not during a play session.
PH_API void restoreNode(PhSceneNode &node, const PhArchive &archive,
                        const PhArchiveRefResolver &refs,
                        const NodeFactory &make);
PH_API void restoreChildren(PhSceneNode &parent, const PhArchive *children,
                            const PhArchiveRefResolver &refs,
                            const NodeFactory &make);

// A copy of `node`'s subtree under fresh ids, made by `make` (a node of the
// kind), with its references resolved: what paste and duplicate put in.
PH_API std::unique_ptr<PhSceneNode> instantiateNode(const PhArchive &node,
                                                    const NodeFactory &make);

// The components under `root` that no loaded plugin could make when they were
// read (PhSceneNode::absentComponents), made now where a plugin turned on has
// registered their types, in the places they were saved at. How many.
PH_API size_t reviveAbsentComponents(PhSceneNode &root);
// The same for values: what the scene, the nodes under `root` and their
// components keep in place of a plugin's object or asset
// (PhReflectionArchive::reviveAbsentValues). How many.
PH_API size_t reviveAbsentValues(PhScene &scene, PhSceneNode &root);

// A node and its subtree as a prefab file (YAML for .prefab / .scene, else by
// extension), whatever its kind. Reading one back is the kind's: it says which
// node to make.
PH_API bool savePrefab(const PhSceneNode &node, const std::string &path);
// The format a scene or prefab file is read and written in.
PH_API PhArchive::Format fileFormat(const std::string &path);

// One component on its own, as a node's list holds it: the unit Copy
// Component carries. instantiateComponent gives it a fresh id; null when the
// archive names no component type this build knows.
PH_API PhArchive saveComponent(const PhComponent &component);
PH_API std::shared_ptr<PhComponent>
instantiateComponent(const PhArchive &component);

// A whole scene: its own reflected values (`sceneType`'s) and the children of
// `root` under "nodes". The name is left out -- a scene is named by its file.
PH_API PhArchive saveScene(const PhScene &scene, PhTypeInfo *sceneType,
                           const PhSceneNode &root,
                           PhArchiveRefTable *refsOut = nullptr);
// Replaces the children of `root` with what `node` holds.
PH_API bool loadScene(PhScene &scene, PhTypeInfo *sceneType, PhSceneNode &root,
                      const PhArchive &node, const NodeFactory &make,
                      PhResourceServer *rs = nullptr,
                      PhAssetServer *as = nullptr);
// Applies `node` onto the live scene in place (restoreChildren): how a play
// session returns the scene to its baseline.
PH_API bool restoreScene(PhScene &scene, PhTypeInfo *sceneType,
                         PhSceneNode &root, const PhArchive &node,
                         const NodeFactory &make,
                         const PhArchiveRefTable *refsIn = nullptr,
                         PhResourceServer *rs = nullptr,
                         PhAssetServer *as = nullptr);

} // namespace PhSceneNodeArchive

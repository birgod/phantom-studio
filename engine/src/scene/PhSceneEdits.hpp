#pragma once

#include "PhApi.hpp"
#include "PhScene.hpp"
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhCommandServer;
class PhNode2d;
class PhNode3d;

// Edits on a set of a scene's objects by id -- the nodes of a 2D or 3D scene,
// or the nodes of a graph -- as the editor makes them from any panel. Each is
// one step to undo through `commands` (null applies directly). Run them on the
// scene's own thread.
//
// Ids that are not this scene's nodes are ignored, and so is a node under
// another of the set: the edit on that one already carries it. The rest are
// taken in document order, so copies come out in the order the tree shows.

// The nodes an edit on `ids` acts on, by the rules above.
PH_API std::vector<std::string>
phTopmostSceneObjects(PhScene &scene, std::span<const std::string> ids);

// Deletes them (locked ones stay). Returns how many went.
PH_API size_t phDeleteSceneObjects(PhScene &scene, PhCommandServer *commands,
                                   std::span<const std::string> ids);

// A copy of each right after its original. Returns the copies' ids.
PH_API std::vector<std::string>
phDuplicateSceneObjects(PhScene &scene, PhCommandServer *commands,
                        std::span<const std::string> ids);

// The text a clipboard carries for them: the subtrees and the kind of scene
// they came from. Empty when there is nothing to copy.
PH_API std::string phCopySceneObjects(PhScene &scene,
                                      std::span<const std::string> ids);

// Whether `text` is a copy that can go into a scene of `type`. A subtree only
// means something in a scene of the kind it came from.
PH_API bool phCanPasteSceneObjects(PhScene::SceneType type,
                                   std::string_view text);

// Puts a copy under `parentId` (empty: the root, or the graph's top level),
// right after its child `afterId` when that is given, else at the end. Returns
// the new ids; none when the text is not a copy for this scene.
PH_API std::vector<std::string>
phPasteSceneObjects(PhScene &scene, PhCommandServer *commands,
                    std::string_view text, const std::string &parentId,
                    const std::string &afterId = {});

// Puts a node made by a drop (PhDropServer) into a 3D scene, under `parentId`
// (empty or not found: the root) at child `index`. A subtree that carries
// physics but no world of its own -- a prefab of loose bodies, say -- gets one
// when the scene has none, or it would not simulate. Returns the node's id;
// empty when there is no node or the scene is not 3D. Every place a drop makes
// a 3D node goes through here, so the outliner and the viewport cannot differ.
PH_API std::string phInsertDroppedNode3d(PhScene &scene,
                                         PhCommandServer *commands,
                                         std::unique_ptr<PhNode3d> node,
                                         const std::string &parentId,
                                         size_t index = 0);

// `name`, or the first of "name (1)", "name (2)" ... no child of `parent`
// holds yet. A name already numbered is numbered again, not twice.
PH_API std::string phUniqueChildName(const PhNode3d *parent,
                                     const std::string &name);
PH_API std::string phUniqueChildName(const PhNode2d *parent,
                                     const std::string &name);

// The node `id` hangs under; empty at the top level (or for no node).
PH_API std::string phSceneObjectParentId(PhScene &scene, const std::string &id);

// Every node a person could pick in the viewport: not hidden from the
// hierarchy, not unselectable, not locked. In document order.
PH_API std::vector<std::string> phSelectableSceneObjects(PhScene &scene);

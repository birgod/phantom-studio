#include "PhSceneEdits.hpp"

#include "PhAddGraphNodeCommand.hpp"
#include "PhArchive.hpp"
#include "PhCommandServer.hpp"
#include "PhDeleteNodeCommand.hpp"
#include "PhGraphArchive.hpp"
#include "PhGraphInterfaceNode.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhGroupNode.hpp"
#include "PhInsertNodeCommand.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhRemoveGraphNodeCommand.hpp"
#include "PhScene2d.hpp"
#include "PhScene2dArchive.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include <algorithm>
#include <memory>
#include <unordered_set>

namespace {

// Clipboard envelope: the node archives plus the kind of scene they came from,
// so a paste can turn down a 2D subtree dropped on a 3D scene. Text (TOML)
// keeps a copy readable and pasteable outside the editor.
constexpr auto kKindKey = "phantomSceneKind";
constexpr auto kNodesKey = "nodes";

const char *kindOf(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return "scene3d";
  case PhScene::SceneType::Scene2D:
    return "scene2d";
  case PhScene::SceneType::SceneGraph:
    return "graph";
  case PhScene::SceneType::Custom:
    break;
  }
  return "";
}

// The parent an edit moves through, whatever kind of node it is.
PhObject *parentOf(PhObject *object) {
  if (auto *node = dynamic_cast<PhNode3d *>(object))
    return node->getParent();
  if (auto *node = dynamic_cast<PhNode2d *>(object))
    return node->getParent();
  if (auto *node = dynamic_cast<PhGraphNode *>(object))
    return node->getParent();
  return nullptr;
}

bool isNode(PhObject *object) {
  return dynamic_cast<PhNode3d *>(object) || dynamic_cast<PhNode2d *>(object) ||
         dynamic_cast<PhGraphNode *>(object);
}

// "Foo" -> "Foo (1)" when the parent already holds a "Foo". Copies keep their
// own name only if it is still free among their new siblings. A name that is
// already numbered is numbered again, not twice: "Foo (1)" -> "Foo (2)".
template <typename NodeT>
std::string uniqueChildName(NodeT *parent, const std::string &name) {
  auto taken = [&](const std::string &candidate) {
    for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
      if (parent->getChild(i)->getName() == candidate)
        return true;
    return false;
  };
  if (!taken(name))
    return name;
  std::string stem = name;
  if (const size_t open = name.rfind(" ("); open != std::string::npos &&
                                            name.ends_with(')') &&
                                            open + 3 < name.size()) {
    const std::string digits = name.substr(open + 2, name.size() - open - 3);
    if (std::ranges::all_of(digits,
                            [](char c) { return c >= '0' && c <= '9'; }))
      stem = name.substr(0, open);
  }
  for (int n = 1;; ++n) {
    const std::string candidate = stem + " (" + std::to_string(n) + ")";
    if (!taken(candidate))
      return candidate;
  }
}

template <typename NodeT> size_t childIndexOf(NodeT *parent, NodeT *child) {
  for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
    if (parent->getChild(i) == child)
      return i;
  return parent ? parent->getChildCount() : 0;
}

std::string groupIdOf(const PhGraphNode &node) {
  return node.getParent() ? node.getParent()->getId() : std::string{};
}

// A graph copy lands beside its original rather than exactly on top of it.
const PhVector2f kGraphCopyOffset{24.0f, 24.0f};

template <typename NodeT>
bool deleteNode(PhCommandServer *commands, NodeT *node) {
  if (commands) {
    commands->execute(std::make_unique<PhDeleteNodeCommand<NodeT>>(node));
    return node->getParent() == nullptr;
  }
  auto *parent = node->getParent();
  if (!parent)
    return false;
  parent->removeChild(node);
  delete node;
  return true;
}

template <typename NodeT>
void insertNode(PhCommandServer *commands, NodeT *parent,
                std::unique_ptr<NodeT> node, const char *label, size_t index) {
  if (commands)
    commands->execute(std::make_unique<PhInsertNodeCommand<NodeT>>(
        parent, std::move(node), label, index));
  else
    parent->insertChild(node.release(),
                        std::min(index, parent->getChildCount()));
}

void addGraphNode(PhCommandServer *commands, PhGraphScene &graph,
                  std::shared_ptr<PhGraphNode> node,
                  const std::string &groupId) {
  if (commands)
    commands->execute(std::make_unique<PhAddGraphNodeCommand>(
        &graph, std::move(node), groupId));
  else
    graph.addNodeToGroup(groupId, std::move(node));
}

// Copies `archive` into `parent` (a 2D/3D node) as its child at `index`. The
// copy stays alive once inserted (the parent or the command owns it).
template <typename NodeT, typename ArchiveT>
NodeT *pasteNode(PhCommandServer *commands, NodeT *parent,
                 const PhArchive &archive, const char *label, size_t index) {
  std::unique_ptr<NodeT> node(ArchiveT::instantiateNode(archive));
  if (!parent || !node)
    return nullptr;
  node->setName(uniqueChildName(parent, node->getName()));
  NodeT *copy = node.get();
  insertNode(commands, parent, std::move(node), label, index);
  return copy;
}

// The topmost of `ids`, resolved once: a lookup by id walks the whole scene,
// and an edit on everything (select all, delete) must not do so per object.
// None is under another, so editing one leaves the others standing.
std::vector<PhObject *> topmostObjects(PhScene &scene,
                                       std::span<const std::string> ids) {
  const std::unordered_set<std::string_view> wantedIds(ids.begin(), ids.end());
  const auto objects = scene.collectObjects();
  std::unordered_set<PhObject *> wanted;
  for (auto *object : objects)
    if (object && isNode(object) && wantedIds.contains(object->getId()))
      wanted.insert(object);

  std::vector<PhObject *> topmost;
  for (auto *object : objects) {
    if (!wanted.contains(object))
      continue;
    bool carried = false;
    for (auto *p = parentOf(object); p && !carried; p = parentOf(p))
      carried = wanted.contains(p);
    if (!carried)
      topmost.push_back(object);
  }
  return topmost;
}

} // namespace

std::vector<std::string>
phTopmostSceneObjects(PhScene &scene, std::span<const std::string> ids) {
  std::vector<std::string> topmost;
  for (auto *object : topmostObjects(scene, ids))
    topmost.push_back(object->getId());
  return topmost;
}

size_t phDeleteSceneObjects(PhScene &scene, PhCommandServer *commands,
                            std::span<const std::string> ids) {
  const auto targets = topmostObjects(scene, ids);
  PhCommandGroupScope group(commands, targets.size(), "Delete Nodes");
  size_t removed = 0;
  for (auto *object : targets) {
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      if (!node->isLockedInHierarchy() && deleteNode(commands, node))
        ++removed;
    } else if (auto *node2d = dynamic_cast<PhNode2d *>(object)) {
      if (!node2d->isLockedInHierarchy() && deleteNode(commands, node2d))
        ++removed;
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      auto *graph = dynamic_cast<PhGraphScene *>(&scene);
      // Interface anchors are the group's structure, not things in it.
      if (!graph || graphNode->isLockedInHierarchy() ||
          dynamic_cast<PhGraphInterfaceNode *>(graphNode))
        continue;
      const std::string id = graphNode->getId();
      const std::string groupId = groupIdOf(*graphNode);
      if (commands)
        commands->execute(std::make_unique<PhRemoveGraphNodeCommand>(
            graph, graphNode, groupId));
      else
        graph->removeNodeFromGroup(groupId, graphNode);
      if (!graph->findNodeRecursive(id))
        ++removed;
    }
  }
  return removed;
}

std::vector<std::string>
phDuplicateSceneObjects(PhScene &scene, PhCommandServer *commands,
                        std::span<const std::string> ids) {
  const auto targets = topmostObjects(scene, ids);
  PhCommandGroupScope group(commands, targets.size(), "Duplicate Nodes");
  std::vector<std::string> copies;
  auto duplicate = [&]<typename NodeT, typename ArchiveT>(NodeT *source) {
    auto *parent = source->getParent();
    if (!parent || source->isLockedInHierarchy())
      return;
    if (auto *copy = pasteNode<NodeT, ArchiveT>(
            commands, parent, ArchiveT::saveNode(*source), "Duplicate Node",
            childIndexOf(parent, source) + 1))
      copies.push_back(copy->getId());
  };
  for (auto *object : targets) {
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      duplicate.template operator()<PhNode3d, PhScene3dArchive>(node);
    } else if (auto *node2d = dynamic_cast<PhNode2d *>(object)) {
      duplicate.template operator()<PhNode2d, PhScene2dArchive>(node2d);
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      auto *graph = dynamic_cast<PhGraphScene *>(&scene);
      if (!graph || graphNode->isLockedInHierarchy() ||
          dynamic_cast<PhGraphInterfaceNode *>(graphNode))
        continue;
      auto copy =
          PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(*graphNode));
      if (!copy)
        continue;
      const PhVector2f &at = graphNode->position();
      copy->setPosition(
          {at.x() + kGraphCopyOffset.x(), at.y() + kGraphCopyOffset.y()});
      copies.push_back(copy->getId());
      addGraphNode(commands, *graph, std::move(copy), groupIdOf(*graphNode));
    }
  }
  return copies;
}

std::string phCopySceneObjects(PhScene &scene,
                               std::span<const std::string> ids) {
  PhArchive nodes = PhArchive::array();
  for (auto *object : topmostObjects(scene, ids)) {
    if (auto *node = dynamic_cast<PhNode3d *>(object))
      nodes.push(PhScene3dArchive::saveNode(*node));
    else if (auto *node2d = dynamic_cast<PhNode2d *>(object))
      nodes.push(PhScene2dArchive::saveNode(*node2d));
    else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object))
      nodes.push(PhGraphArchive::saveNode(*graphNode));
  }
  if (nodes.size() == 0)
    return {};
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(std::string(kindOf(scene.getSceneType())));
  doc[kNodesKey] = std::move(nodes);
  return doc.dump(PhArchive::Format::TOML);
}

namespace {

// The archives a copy carries, when it is a copy for a scene of `type`.
std::vector<PhArchive> archivesFor(PhScene::SceneType type,
                                   std::string_view text) {
  if (text.empty())
    return {};
  bool ok = false;
  const PhArchive doc =
      PhArchive::parse(std::string(text), PhArchive::Format::TOML, &ok);
  if (!ok)
    return {};
  const PhArchive *kind = doc.find(kKindKey);
  const PhArchive *nodes = doc.find(kNodesKey);
  if (!kind || !kind->isString() || kind->asString() != kindOf(type) ||
      !nodes || !nodes->isArray())
    return {};
  return nodes->elements();
}

} // namespace

bool phCanPasteSceneObjects(PhScene::SceneType type, std::string_view text) {
  return !archivesFor(type, text).empty();
}

std::vector<std::string> phPasteSceneObjects(PhScene &scene,
                                             PhCommandServer *commands,
                                             std::string_view text,
                                             const std::string &parentId,
                                             const std::string &afterId) {
  const auto archives = archivesFor(scene.getSceneType(), text);
  PhCommandGroupScope group(commands, archives.size(), "Paste Nodes");
  std::vector<std::string> pasted;
  PhObject *parentObject =
      parentId.empty() ? nullptr : scene.findObjectById(parentId);
  // Each copy goes after the one before it, so they keep their order.
  PhObject *previous =
      afterId.empty() ? nullptr : scene.findObjectById(afterId);
  auto pasteInto = [&]<typename NodeT, typename ArchiveT>(
                       NodeT *root, const PhArchive &archive) -> NodeT * {
    auto *parent =
        parentId.empty() ? root : dynamic_cast<NodeT *>(parentObject);
    auto *after = dynamic_cast<NodeT *>(previous);
    const size_t index = after && after->getParent() == parent
                             ? childIndexOf(parent, after) + 1
                             : SIZE_MAX;
    return pasteNode<NodeT, ArchiveT>(commands, parent, archive, "Paste Node",
                                      index);
  };
  for (const auto &archive : archives) {
    PhObject *copy = nullptr;
    if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene)) {
      copy = pasteInto.template operator()<PhNode3d, PhScene3dArchive>(
          scene3d->getRootNode(), archive);
    } else if (auto *scene2d = dynamic_cast<PhScene2d *>(&scene)) {
      copy = pasteInto.template operator()<PhNode2d, PhScene2dArchive>(
          scene2d->getRootNode(), archive);
    } else if (auto *graph = dynamic_cast<PhGraphScene *>(&scene)) {
      if (auto node = PhGraphArchive::instantiateNode(archive)) {
        copy = node.get();
        addGraphNode(commands, *graph, std::move(node), parentId);
      }
    }
    if (copy) {
      previous = copy;
      pasted.push_back(copy->getId());
    }
  }
  return pasted;
}

std::string phSceneObjectParentId(PhScene &scene, const std::string &id) {
  auto *parent = parentOf(scene.findObjectById(id));
  if (!parent)
    return {};
  // The root of a 2D/3D scene stands for the top level, as no parent does.
  if (!dynamic_cast<PhGraphNode *>(parent) && !parentOf(parent))
    return {};
  return parent->getId();
}

std::vector<std::string> phSelectableSceneObjects(PhScene &scene) {
  std::vector<std::string> ids;
  for (auto *object : scene.collectObjects()) {
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      if (!node->hasFlag(PhNodeFlag::NotSelectable) &&
          !node->hasFlag(PhNodeFlag::HiddenInHierarchy) &&
          !node->isLockedInHierarchy())
        ids.push_back(node->getId());
    } else if (auto *node2d = dynamic_cast<PhNode2d *>(object)) {
      if (!node2d->hasFlag(PhNode2dFlag::NotSelectable) &&
          !node2d->hasFlag(PhNode2dFlag::HiddenInHierarchy) &&
          !node2d->isLockedInHierarchy())
        ids.push_back(node2d->getId());
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      if (!graphNode->isLockedInHierarchy())
        ids.push_back(graphNode->getId());
    }
  }
  return ids;
}

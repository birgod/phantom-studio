#include "PhSceneEdits.hpp"

#include "PhAddGraphNodeCommand.hpp"
#include "PhArchive.hpp"
#include "PhCommandServer.hpp"
#include "PhConnectGraphCommand.hpp"
#include "PhDeleteNodeCommand.hpp"
#include "PhGraphArchive.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphContainer.hpp"
#include "PhGraphInterfaceNode.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhGroupNode.hpp"
#include "PhInsertNodeCommand.hpp"
#include "PhLayer.hpp"
#include "PhLog.hpp"
#include "PhNode3d.hpp"
#include "PhPhysicsWorldComponent3d.hpp"
#include "PhRemoveGraphNodeCommand.hpp"
#include "PhRigidBodyComponent3d.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhSceneComposite.hpp"
#include "PhSceneCompositeArchive.hpp"
#include "PhSceneIdRemap.hpp"
#include <algorithm>
#include <memory>
#include <optional>
#include <unordered_map>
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
  case PhScene::SceneType::SceneComposite:
    return "sceneComposite";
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
  if (auto *node = dynamic_cast<PhLayer *>(object))
    return node->getParent();
  if (auto *node = dynamic_cast<PhGraphNode *>(object))
    return node->getParent();
  return nullptr;
}

bool isNode(PhObject *object) {
  return dynamic_cast<PhNode3d *>(object) || dynamic_cast<PhLayer *>(object) ||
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
  parent->takeChild(node);
  return true;
}

template <typename NodeT>
void insertNode(PhCommandServer *commands, NodeT *parent,
                std::unique_ptr<NodeT> node, const char *label, size_t index) {
  if (commands)
    commands->execute(std::make_unique<PhInsertNodeCommand<NodeT>>(
        parent, std::move(node), label, index));
  else
    parent->insertChild(std::move(node), index);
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

// Graph nodes travel with the links among them. The nodes and those links go
// in one document whose ids are freshened at once (PhSceneIdRemap), so a link
// between two of the copied nodes joins their copies, not the originals.
constexpr auto kLinksKey = "connections";

PhArchive linksAmong(PhGraphScene &graph,
                     const std::vector<PhGraphNode *> &nodes) {
  const std::unordered_set<const PhGraphNode *> copied(nodes.begin(),
                                                       nodes.end());
  std::unordered_set<PhGraphContainer *> containers;
  for (auto *node : nodes)
    if (auto *container = graph.containerForGroup(groupIdOf(*node)))
      containers.insert(container);
  PhArchive links = PhArchive::array();
  for (auto *container : containers)
    for (auto *connection : container->getConnections()) {
      auto *from = connection->fromPort();
      auto *to = connection->toPort();
      if (!from || !to || !copied.contains(from->getNode()) ||
          !copied.contains(to->getNode()))
        continue;
      PhArchive link = PhArchive::object();
      link["from"] = PhArchive(from->getId());
      link["to"] = PhArchive(to->getId());
      links.push(std::move(link));
    }
  return links;
}

// Adds the nodes of `doc` (ids already fresh) to the group `groupOf(i)` says,
// moved by `offset`, then links them as `doc` says. Returns the new ids.
template <typename GroupOf>
std::vector<std::string> addGraphCopies(PhGraphScene &graph,
                                        PhCommandServer *commands,
                                        const PhArchive &doc, GroupOf groupOf,
                                        const PhVector2f &offset) {
  std::vector<std::string> ids;
  std::unordered_map<std::string, std::string> groupOfNode;
  const PhArchive *nodes = doc.find(kNodesKey);
  for (size_t i = 0; nodes && i < nodes->size(); ++i) {
    auto node = PhGraphArchive::createNode(nodes->elements()[i]);
    if (!node)
      continue;
    const PhVector2f &at = node->position();
    node->setPosition({at.x() + offset.x(), at.y() + offset.y()});
    const std::string group = groupOf(i);
    ids.push_back(node->getId());
    groupOfNode[node->getId()] = group;
    addGraphNode(commands, graph, std::move(node), group);
  }
  if (const PhArchive *links = doc.find(kLinksKey); links && links->isArray())
    for (const auto &link : links->elements()) {
      auto *from = graph.findPort(link.find("from")->asString());
      auto *to = graph.findPort(link.find("to")->asString());
      if (!from || !to || !from->getNode())
        continue;
      const std::string &group = groupOfNode[from->getNode()->getId()];
      if (commands)
        commands->execute(
            std::make_unique<PhConnectGraphCommand>(&graph, from, to, group));
      else if (auto *container = graph.containerForGroup(group))
        container->connect(from, to);
    }
  return ids;
}

// One node of either tree, with everything under it, as an archive and back.
PhArchive saveSubtree(const PhNode3d &node) {
  return PhScene3dArchive::saveNode(node);
}
PhArchive saveSubtree(const PhLayer &layer) {
  return PhSceneCompositeArchive::saveLayer(layer);
}
std::unique_ptr<PhNode3d> instantiateSubtree(const PhArchive &archive,
                                             const PhNode3d *) {
  return PhScene3dArchive::instantiateNode(archive);
}
std::unique_ptr<PhLayer> instantiateSubtree(const PhArchive &archive,
                                            const PhLayer *) {
  return PhSceneCompositeArchive::instantiateLayer(archive);
}

// Copies `archive` into `parent` (a 3D node or a layer) as its child at
// `index`. The copy stays alive once inserted (the parent or the command owns
// it).
template <typename NodeT>
NodeT *pasteNode(PhCommandServer *commands, NodeT *parent,
                 const PhArchive &archive, const char *label, size_t index) {
  std::unique_ptr<NodeT> node =
      instantiateSubtree(archive, static_cast<const NodeT *>(nullptr));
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

std::string phInsertDroppedNode3d(PhScene &scene, PhCommandServer *commands,
                                  std::unique_ptr<PhNode3d> node,
                                  const std::string &parentId, size_t index) {
  if (!node || scene.getSceneType() != PhScene::SceneType::Scene3D)
    return {};
  auto &scene3d = static_cast<PhScene3d &>(scene);
  PhNode3d *root = scene3d.getRootNode();
  if (!root)
    return {};
  PhNode3d *parent =
      parentId.empty()
          ? nullptr
          : dynamic_cast<PhNode3d *>(scene3d.findObjectById(parentId));
  if (!parent)
    parent = root;
  // Checked before the node is moved into the scene; an imported model brings
  // its own world.
  const bool hasPhysics =
      node->getComponentInChildren<PhRigidBodyComponent3d>() != nullptr;
  const bool bringsWorld =
      node->getComponentInChildren<PhPhysicsWorldComponent3d>() != nullptr;
  std::string id = node->getId();
  const std::string name = node->getName();
  const std::string label = "Add " + name;
  if (commands)
    commands->execute(std::make_unique<PhInsertNodeCommand<PhNode3d>>(
        parent, std::move(node), label, index));
  else
    parent->insertChild(std::move(node), index);
  if (hasPhysics && !bringsWorld && scene3d.getPhysicsWorlds().empty())
    if (auto *worldNode = scene3d.createNode("Physics World")) {
      worldNode->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
      // Said, not done quietly: a node the user did not ask for has appeared,
      // and the world's settings (gravity, backend) are now theirs to check.
      PH_LOG_WARN("'{}' has physics but the scene had no physics world, so "
                  "'Physics World' was added to the scene",
                  name);
    }
  return id;
}

std::string phUniqueChildName(const PhNode3d *parent, const std::string &name) {
  return uniqueChildName(parent, name);
}

std::string phUniqueChildName(const PhLayer *parent, const std::string &name) {
  return uniqueChildName(parent, name);
}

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
    } else if (auto *node2d = dynamic_cast<PhLayer *>(object)) {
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
  std::vector<PhGraphNode *> graphSources;
  auto duplicate = [&]<typename NodeT>(NodeT *source) {
    auto *parent = source->getParent();
    if (!parent || source->isLockedInHierarchy())
      return;
    if (auto *copy =
            pasteNode(commands, parent, saveSubtree(*source), "Duplicate Node",
                      childIndexOf(parent, source) + 1))
      copies.push_back(copy->getId());
  };
  for (auto *object : targets) {
    if (auto *node = dynamic_cast<PhNode3d *>(object)) {
      duplicate(node);
    } else if (auto *layer = dynamic_cast<PhLayer *>(object)) {
      duplicate(layer);
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      if (!graphNode->isLockedInHierarchy() &&
          !dynamic_cast<PhGraphInterfaceNode *>(graphNode))
        graphSources.push_back(graphNode);
    }
  }
  if (auto *graph = dynamic_cast<PhGraphScene *>(&scene);
      graph && !graphSources.empty()) {
    PhArchive doc = PhArchive::object();
    PhArchive nodes = PhArchive::array();
    for (auto *source : graphSources)
      nodes.push(PhGraphArchive::saveNode(*source));
    doc[kNodesKey] = std::move(nodes);
    doc[kLinksKey] = linksAmong(*graph, graphSources);
    PhSceneIdRemap::freshen(doc);
    auto ids = addGraphCopies(
        *graph, commands, doc,
        [&](size_t i) { return groupIdOf(*graphSources[i]); },
        kGraphCopyOffset);
    copies.insert(copies.end(), ids.begin(), ids.end());
  }
  return copies;
}

std::string phCopySceneObjects(PhScene &scene,
                               std::span<const std::string> ids) {
  PhArchive nodes = PhArchive::array();
  std::vector<PhGraphNode *> graphNodes;
  for (auto *object : topmostObjects(scene, ids)) {
    if (auto *node = dynamic_cast<PhNode3d *>(object))
      nodes.push(PhScene3dArchive::saveNode(*node));
    else if (auto *layer = dynamic_cast<PhLayer *>(object))
      nodes.push(PhSceneCompositeArchive::saveLayer(*layer));
    else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      nodes.push(PhGraphArchive::saveNode(*graphNode));
      graphNodes.push_back(graphNode);
    }
  }
  if (nodes.size() == 0)
    return {};
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(std::string(kindOf(scene.getSceneType())));
  doc[kNodesKey] = std::move(nodes);
  if (auto *graph = dynamic_cast<PhGraphScene *>(&scene))
    doc[kLinksKey] = linksAmong(*graph, graphNodes);
  return doc.dump(PhArchive::Format::TOML);
}

namespace {

// The copy `text` holds, when it is a copy for a scene of `type` with
// something in it; null otherwise.
std::optional<PhArchive> copyFor(PhScene::SceneType type,
                                 std::string_view text) {
  if (text.empty())
    return std::nullopt;
  bool ok = false;
  PhArchive doc =
      PhArchive::parse(std::string(text), PhArchive::Format::TOML, &ok);
  if (!ok)
    return std::nullopt;
  const PhArchive *kind = doc.find(kKindKey);
  const PhArchive *nodes = doc.find(kNodesKey);
  if (!kind || !kind->isString() || kind->asString() != kindOf(type) ||
      !nodes || !nodes->isArray() || nodes->size() == 0)
    return std::nullopt;
  return doc;
}

} // namespace

bool phCanPasteSceneObjects(PhScene::SceneType type, std::string_view text) {
  return copyFor(type, text).has_value();
}

std::vector<std::string> phPasteSceneObjects(PhScene &scene,
                                             PhCommandServer *commands,
                                             std::string_view text,
                                             const std::string &parentId,
                                             const std::string &afterId) {
  auto doc = copyFor(scene.getSceneType(), text);
  if (!doc)
    return {};
  // A graph copy is placed as a whole, links and all.
  if (auto *graph = dynamic_cast<PhGraphScene *>(&scene)) {
    PhSceneIdRemap::freshen(*doc);
    const PhArchive *links = doc->find(kLinksKey);
    PhCommandGroupScope group(
        commands, doc->find(kNodesKey)->size() + (links ? links->size() : 0),
        "Paste Nodes");
    return addGraphCopies(
        *graph, commands, *doc, [&](size_t) { return parentId; },
        PhVector2f(0.0f, 0.0f));
  }
  const auto &archives = doc->find(kNodesKey)->elements();
  PhCommandGroupScope group(commands, archives.size(), "Paste Nodes");
  std::vector<std::string> pasted;
  PhObject *parentObject =
      parentId.empty() ? nullptr : scene.findObjectById(parentId);
  // Each copy goes after the one before it, so they keep their order.
  PhObject *previous =
      afterId.empty() ? nullptr : scene.findObjectById(afterId);
  auto pasteInto = [&]<typename NodeT>(NodeT *root,
                                       const PhArchive &archive) -> NodeT * {
    auto *parent =
        parentId.empty() ? root : dynamic_cast<NodeT *>(parentObject);
    auto *after = dynamic_cast<NodeT *>(previous);
    const size_t index = after && after->getParent() == parent
                             ? childIndexOf(parent, after) + 1
                             : SIZE_MAX;
    return pasteNode(commands, parent, archive, "Paste Node", index);
  };
  for (const auto &archive : archives) {
    PhObject *copy = nullptr;
    if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene)) {
      copy = pasteInto(scene3d->getRootNode(), archive);
    } else if (auto *sceneComposite =
                   dynamic_cast<PhSceneComposite *>(&scene)) {
      copy = pasteInto(sceneComposite->getRootLayer(), archive);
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
    } else if (auto *node2d = dynamic_cast<PhLayer *>(object)) {
      if (!node2d->hasFlag(PhLayerFlag::NotSelectable) &&
          !node2d->hasFlag(PhLayerFlag::HiddenInHierarchy) &&
          !node2d->isLockedInHierarchy())
        ids.push_back(node2d->getId());
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      if (!graphNode->isLockedInHierarchy())
        ids.push_back(graphNode->getId());
    }
  }
  return ids;
}

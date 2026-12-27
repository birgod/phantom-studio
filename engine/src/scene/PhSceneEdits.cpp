#include "scene/PhSceneEdits.hpp"

#include "command/PhCommandServer.hpp"
#include "command/graph/PhAddGraphNodeCommand.hpp"
#include "command/graph/PhConnectGraphCommand.hpp"
#include "command/graph/PhRemoveGraphNodeCommand.hpp"
#include "command/node/PhDeleteNodeCommand.hpp"
#include "command/node/PhInsertNodeCommand.hpp"
#include "core/PhLog.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeArchive.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhIdRemap.hpp"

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
  if (auto *node = dynamic_cast<PhSceneNode *>(object))
    return node->parentNode();
  if (auto *node = dynamic_cast<PhGraphNode *>(object))
    return node->parent();
  return nullptr;
}

bool isNode(PhObject *object) {
  return dynamic_cast<PhSceneNode *>(object) ||
         dynamic_cast<PhGraphNode *>(object);
}

// "Foo" -> "Foo (1)" when the parent already holds a "Foo". Copies keep their
// own name only if it is still free among their new siblings. A name that is
// already numbered is numbered again, not twice: "Foo (1)" -> "Foo (2)".
template <typename NodeT>
std::string uniqueChildName(NodeT *parent, const std::string &name) {
  auto taken = [&](const std::string &candidate) {
    for (size_t i = 0; parent && i < parent->childCount(); ++i)
      if (parent->childNode(i)->name() == candidate)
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

size_t childIndexOf(PhSceneNode *parent, PhSceneNode *child) {
  for (size_t i = 0; parent && i < parent->childCount(); ++i)
    if (parent->childNode(i) == child)
      return i;
  return parent ? parent->childCount() : 0;
}

std::string groupIdOf(const PhGraphNode &node) {
  return node.parent() ? node.parent()->id() : std::string{};
}

// A graph copy lands beside its original rather than exactly on top of it.
const PhVector2f kGraphCopyOffset{24.0f, 24.0f};

// True when it is gone: a node the command could not take stays, and so does
// one that a model is made of.
bool deleteNode(PhCommandServer *commands, PhSceneNode *node) {
  if (node->hasFlag(PhNodeFlag::OfModel)) {
    PH_LOG_WARN("'{}' is a part of a model and stays there: switch it off to "
                "do without it",
                node->name());
    return false;
  }
  if (commands) {
    const PhRef<PhSceneNode> ref(node);
    commands->execute(std::make_unique<PhDeleteNodeCommand>(node));
    return !ref.get() || !ref.get()->parentNode();
  }
  auto *parent = node->parentNode();
  if (!parent)
    return false;
  parent->takeChildNode(node);
  return true;
}

void insertNode(PhCommandServer *commands, PhSceneNode *parent,
                std::unique_ptr<PhSceneNode> node, const char *label,
                size_t index) {
  if (commands)
    commands->execute(std::make_unique<PhInsertNodeCommand>(
        parent, std::move(node), label, index));
  else
    parent->insertChildNode(std::move(node), index);
}

// The graph a Graph Scene plays; null for any other scene.
PhGraph *graphOf(PhScene &scene) {
  auto *graphScene = dynamic_cast<PhGraphScene *>(&scene);
  return graphScene ? &graphScene->graph() : nullptr;
}

void addGraphNode(PhCommandServer *commands, PhGraph &graph,
                  std::shared_ptr<PhGraphNode> node,
                  const std::string &groupId) {
  if (commands)
    commands->execute(std::make_unique<PhAddGraphNodeCommand>(
        &graph, std::move(node), groupId));
  else
    graph.addNodeToGroup(groupId, std::move(node));
}

// Graph nodes travel with the links among them. The nodes and those links go
// in one document whose ids are freshened at once (PhIdRemap), so a link
// between two of the copied nodes joins their copies, not the originals.
constexpr auto kLinksKey = "connections";

PhArchive linksAmong(PhGraph &graph, const std::vector<PhGraphNode *> &nodes) {
  const std::unordered_set<const PhGraphNode *> copied(nodes.begin(),
                                                       nodes.end());
  std::unordered_set<PhGraphContainer *> containers;
  for (auto *node : nodes)
    if (auto *container = graph.containerForGroup(groupIdOf(*node)))
      containers.insert(container);
  PhArchive links = PhArchive::array();
  for (auto *container : containers)
    for (auto *connection : container->connections()) {
      auto *from = connection->fromPort();
      auto *to = connection->toPort();
      if (!from || !to || !copied.contains(from->node()) ||
          !copied.contains(to->node()))
        continue;
      PhArchive link = PhArchive::object();
      link["from"] = PhArchive(from->id());
      link["to"] = PhArchive(to->id());
      if (!connection->points().empty()) {
        PhArchive points = PhArchive::array();
        for (const PhVector2f &point : connection->points())
          points.push(
              PhArchive::arrayOf(std::vector<float>{point.x(), point.y()}));
        link["points"] = std::move(points);
      }
      links.push(std::move(link));
    }
  return links;
}

// Where a copied link goes on its way, moved by `offset`.
std::vector<PhVector2f> pointsOf(const PhArchive &link,
                                 const PhVector2f &offset) {
  std::vector<PhVector2f> points;
  const PhArchive *list = link.find("points");
  if (!list || !list->isArray())
    return points;
  for (const PhArchive &point : list->elements())
    if (point.isArray() && point.size() == 2)
      points.emplace_back(
          static_cast<float>(point.elements()[0].asDouble()) + offset.x(),
          static_cast<float>(point.elements()[1].asDouble()) + offset.y());
  return points;
}

// Adds the nodes of `doc` (ids already fresh) to the group `groupOf(i)` says,
// moved by `offset`, then links them as `doc` says. Returns the new ids.
template <typename GroupOf>
std::vector<std::string>
addGraphCopies(PhGraph &graph, PhCommandServer *commands, const PhArchive &doc,
               GroupOf groupOf, const PhVector2f &offset) {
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
    ids.push_back(node->id());
    groupOfNode[node->id()] = group;
    addGraphNode(commands, graph, std::move(node), group);
  }
  if (const PhArchive *links = doc.find(kLinksKey); links && links->isArray())
    for (const auto &link : links->elements()) {
      auto *from = graph.findPort(link.find("from")->asString());
      auto *to = graph.findPort(link.find("to")->asString());
      if (!from || !to || !from->node())
        continue;
      const std::string &group = groupOfNode[from->node()->id()];
      const std::vector<PhVector2f> points = pointsOf(link, offset);
      if (commands) {
        auto connect =
            std::make_unique<PhConnectGraphCommand>(&graph, from, to, group);
        connect->setPoints(points);
        commands->execute(std::move(connect));
      } else if (auto *container = graph.containerForGroup(group)) {
        if (auto *connection = container->connect(from, to))
          connection->setPoints(points);
      }
    }
  return ids;
}

// One node of any kind, with everything under it, as an archive and back.
PhArchive saveSubtree(const PhSceneNode &node) {
  return PhSceneNodeArchive::saveForCopy(node, PhSceneNodeArchive::resolver());
}

// Copies `archive` into `parent` as its child at `index`, as a node of the
// parent's kind. The copy stays alive once inserted (the parent or the
// command owns it).
PhSceneNode *pasteNode(PhCommandServer *commands, PhSceneNode *parent,
                       const PhArchive &archive, const char *label,
                       size_t index) {
  if (!parent)
    return nullptr;
  auto node = PhSceneNodeArchive::instantiateNode(
      archive, [parent] { return parent->makeNode("Node"); });
  if (!node)
    return nullptr;
  node->setName(uniqueChildName(parent, node->name()));
  PhSceneNode *copy = node.get();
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
    if (object && isNode(object) && wantedIds.contains(object->id()))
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
  if (!node || scene.sceneType() != PhScene::SceneType::Scene3D)
    return {};
  auto &scene3d = static_cast<PhScene3d &>(scene);
  PhNode3d *root = scene3d.rootNode();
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
  std::string id = node->id();
  const std::string name = node->name();
  const std::string label = "Add " + name;
  if (commands)
    commands->execute(std::make_unique<PhInsertNodeCommand>(
        parent, std::move(node), label, index));
  else
    parent->insertChild(std::move(node), index);
  if (hasPhysics && !bringsWorld && scene3d.physicsWorlds().empty())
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

std::string phUniqueChildName(const PhSceneNode *parent,
                              const std::string &name) {
  return uniqueChildName(parent, name);
}

std::vector<std::string>
phTopmostSceneObjects(PhScene &scene, std::span<const std::string> ids) {
  std::vector<std::string> topmost;
  for (auto *object : topmostObjects(scene, ids))
    topmost.push_back(object->id());
  return topmost;
}

size_t phDeleteSceneObjects(PhScene &scene, PhCommandServer *commands,
                            std::span<const std::string> ids) {
  const auto targets = topmostObjects(scene, ids);
  PhCommandGroupScope group(commands, targets.size(), "Delete Nodes");
  size_t removed = 0;
  for (auto *object : targets) {
    if (auto *node = dynamic_cast<PhSceneNode *>(object)) {
      if (!node->isLockedInHierarchy() && deleteNode(commands, node))
        ++removed;
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      auto *graph = graphOf(scene);
      // Interface anchors are the group's structure, not things in it.
      if (!graph || graphNode->isLockedInHierarchy() ||
          dynamic_cast<PhGraphInterfaceNode *>(graphNode))
        continue;
      const std::string id = graphNode->id();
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
  auto duplicate = [&](PhSceneNode *source) {
    auto *parent = source->parentNode();
    if (!parent || source->isLockedInHierarchy())
      return;
    if (auto *copy =
            pasteNode(commands, parent, saveSubtree(*source), "Duplicate Node",
                      childIndexOf(parent, source) + 1))
      copies.push_back(copy->id());
  };
  for (auto *object : targets) {
    if (auto *node = dynamic_cast<PhSceneNode *>(object)) {
      duplicate(node);
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      if (!graphNode->isLockedInHierarchy() &&
          !dynamic_cast<PhGraphInterfaceNode *>(graphNode))
        graphSources.push_back(graphNode);
    }
  }
  if (auto *graph = graphOf(scene); graph && !graphSources.empty()) {
    PhArchive doc = PhArchive::object();
    PhArchive nodes = PhArchive::array();
    for (auto *source : graphSources)
      nodes.push(PhGraphArchive::saveNode(*source));
    doc[kNodesKey] = std::move(nodes);
    doc[kLinksKey] = linksAmong(*graph, graphSources);
    PhIdRemap::freshen(doc);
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
    if (auto *node = dynamic_cast<PhSceneNode *>(object))
      nodes.push(saveSubtree(*node));
    else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      nodes.push(PhGraphArchive::saveNode(*graphNode));
      graphNodes.push_back(graphNode);
    }
  }
  if (nodes.size() == 0)
    return {};
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(std::string(kindOf(scene.sceneType())));
  doc[kNodesKey] = std::move(nodes);
  if (auto *graph = graphOf(scene))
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
  auto doc = copyFor(scene.sceneType(), text);
  if (!doc)
    return {};
  // A graph copy is placed as a whole, links and all.
  if (auto *graph = graphOf(scene)) {
    PhIdRemap::freshen(*doc);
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
  for (const auto &archive : archives) {
    auto *parent = parentId.empty() ? scene.rootSceneNode()
                                    : dynamic_cast<PhSceneNode *>(parentObject);
    auto *after = dynamic_cast<PhSceneNode *>(previous);
    const size_t index = after && parent && after->parentNode() == parent
                             ? childIndexOf(parent, after) + 1
                             : SIZE_MAX;
    PhObject *copy = pasteNode(commands, parent, archive, "Paste Node", index);
    if (copy) {
      previous = copy;
      pasted.push_back(copy->id());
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
  return parent->id();
}

std::vector<std::string> phSelectableSceneObjects(PhScene &scene) {
  std::vector<std::string> ids;
  for (auto *object : scene.collectObjects()) {
    if (auto *node = dynamic_cast<PhSceneNode *>(object)) {
      if (!node->hasFlag(PhNodeFlag::NotSelectable) && phIsListed(*node) &&
          !node->isLockedInHierarchy() && node->parentNode())
        ids.push_back(node->id());
    } else if (auto *graphNode = dynamic_cast<PhGraphNode *>(object)) {
      if (!graphNode->isLockedInHierarchy())
        ids.push_back(graphNode->id());
    }
  }
  return ids;
}

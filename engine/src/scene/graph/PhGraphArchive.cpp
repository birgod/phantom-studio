#include "scene/graph/PhGraphArchive.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhObject.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"

namespace {

PhArchiveRefResolver makeResolver(PhAssetServer *as) {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.getObjectRef())
      return std::static_pointer_cast<PhObject>(sp)->getId();
    return {};
  };
  r.resolve = [as](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    auto *res = PhEngine::getInstance().findSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::getInstance().findSubsystem<PhAssetServer>();
    if (!res)
      return {};
    auto obj = res->getById(id);
    if (!obj && assets) {
      assets->openAssetById(id);
      obj = res->getById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                    type ? &type->getTypeInfo()
                                         : &typeid(void));
  };
  return r;
}

PhArchive saveNodeImpl(const PhGraphNode &node,
                       const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.getTypeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhGraphNode>();

  PhArchive n = PhReflectionArchive::save(const_cast<PhGraphNode *>(&node),
                                          nodeType, &refs);

  PhArchive ports = PhArchive::array();
  for (auto *p : node.getAllPorts()) {
    if (PhTypeInfo *pt = p->getTypeInfo()) {
      PhArchive port = PhReflectionArchive::save(p, pt, &refs);
      // See isPulseCount(). A data output holds what the node last worked
      // out, which it works out again when it runs: written down, a running
      // graph whose outputs move each frame (a time, a player's position) never
      // matches its file, so saving it would not take it out of modified.
      if (p->isExec() || p->isOutput())
        port.remove("value");
      ports.push(std::move(port));
    }
  }
  n["ports"] = std::move(ports);

  // A group carries its whole sub-graph: child nodes, internal connections and
  // the interface slot records that pair external ports with anchor faces.
  if (const auto *group = dynamic_cast<const PhGroupNode *>(&node);
      group && group->ownsContents()) {
    PhArchive nodes = PhArchive::array();
    for (auto *child : group->container().getNodes())
      nodes.push(saveNodeImpl(*child, refs));
    n["nodes"] = std::move(nodes);

    PhArchive conns = PhArchive::array();
    for (auto *c : group->container().getConnections())
      if (PhTypeInfo *ct = c->getTypeInfo())
        conns.push(PhReflectionArchive::save(c, ct, &refs));
    n["connections"] = std::move(conns);

    PhArchive iface = PhArchive::array();
    for (const auto &slot : group->interfaceSlots()) {
      PhArchive s = PhArchive::object();
      s["id"] = slot.id;
      s["name"] = slot.name;
      s["dataType"] = slot.dataType;
      s["kind"] = static_cast<int64_t>(slot.kind);
      s["direction"] = static_cast<int64_t>(slot.direction);
      s["externalPortId"] = slot.externalPortId;
      s["proxyPortId"] = slot.proxyPortId;
      iface.push(std::move(s));
    }
    n["interface"] = std::move(iface);
  }
  return n;
}

// An exec pin's value counts the pulses it has carried: an event, not state.
// Written down and read back, it arrives as a fresh pulse -- every node that
// watches the pin for a change runs its command as the graph loads (a
// Transport would play, pause and stop on opening). Older files have it; it
// is dropped both ways.
bool isPulseCount(const PhArchive &port) {
  const PhArchive *kind = port.find("kind");
  return kind && kind->asInt() == static_cast<int64_t>(PhGraphPortKind::Exec);
}

std::shared_ptr<PhGraphNode> createNodeImpl(const PhArchive &node,
                                            const PhArchiveRefResolver &refs);

void fillContents(PhGroupNode &group, const PhArchive &archive,
                  const PhArchiveRefResolver &refs) {
  if (const PhArchive *nodes = archive.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNodeImpl(elem, refs))
        group.addNode(std::move(child));

  if (const PhArchive *conns = archive.find("connections");
      conns && conns->isArray())
    for (const auto &elem : conns->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.getObjectRef())
        group.container().addConnection(
            std::static_pointer_cast<PhGraphConnection>(sp));
    }
}

// A wire's ends are in the container it is in.
void bindWires(PhGraphContainer &container) {
  for (auto *conn : container.getConnections()) {
    conn->setFromPort(container.findPortLocal(conn->fromPortId()));
    conn->setToPort(container.findPortLocal(conn->toPortId()));
  }
  for (auto *node : container.getNodes())
    if (auto *group = dynamic_cast<PhGroupNode *>(node);
        group && group->ownsContents())
      bindWires(group->container());
}

std::shared_ptr<PhGraphNode> createNodeImpl(const PhArchive &node,
                                            const PhArchiveRefResolver &refs) {
  PhVariant nv = PhReflectionArchive::create(node, &refs);
  auto sp = nv.getObjectRef();
  if (!sp)
    return nullptr;
  auto graphNode = std::static_pointer_cast<PhGraphNode>(sp);

  // Rebuild ports from the archive so port ids match exactly (connections
  // reference them). What the node declares itself is the code's, not the
  // file's: a declared port keeps its declared type and kind, and one the
  // file does not have (added since it was saved) is added. ⚠️ Taking the
  // file's type instead leaves an old graph with a port no wire can reach.
  struct Declared {
    std::string name;
    PhGraphPortDirection direction;
    std::string dataType;
    PhGraphPortKind kind;
    bool restored = false;
  };
  std::vector<Declared> declared;
  for (auto *p : graphNode->getAllPorts()) {
    declared.push_back(
        {p->getName(), p->direction(), p->dataType(), p->kind()});
    graphNode->removePort(p);
  }

  if (const PhArchive *ports = node.find("ports"); ports && ports->isArray())
    for (PhArchive elem : ports->elements()) {
      if (isPulseCount(elem))
        elem.remove("value");
      PhVariant pv = PhReflectionArchive::create(elem, &refs);
      auto psp = pv.getObjectRef();
      if (!psp)
        continue;
      auto port = std::static_pointer_cast<PhGraphPort>(psp);
      for (auto &d : declared)
        if (!d.restored && d.name == port->getName() &&
            d.direction == port->direction()) {
          port->setDataType(d.dataType);
          port->setKind(d.kind);
          d.restored = true;
          break;
        }
      graphNode->addPort(std::move(port));
    }
  for (const auto &d : declared)
    if (!d.restored) {
      if (d.kind == PhGraphPortKind::Exec)
        d.direction == PhGraphPortDirection::Input
            ? graphNode->addExecInput(d.name)
            : graphNode->addExecOutput(d.name);
      else
        d.direction == PhGraphPortDirection::Input
            ? graphNode->addInput(d.name, d.dataType)
            : graphNode->addOutput(d.name, d.dataType);
    }

  // Rebuild a group's sub-graph. Constructor-created anchors are discarded and
  // replaced by the serialized ones so ids match the connections/slots.
  if (auto *group = dynamic_cast<PhGroupNode *>(graphNode.get());
      group && group->ownsContents()) {
    group->clearContents();
    fillContents(*group, node, refs);

    if (const PhArchive *iface = node.find("interface");
        iface && iface->isArray())
      for (const auto &elem : iface->elements()) {
        PhGraphInterfaceSlot slot;
        if (const auto *v = elem.find("id"))
          slot.id = v->asString();
        if (const auto *v = elem.find("name"))
          slot.name = v->asString();
        if (const auto *v = elem.find("dataType"))
          slot.dataType = v->asString();
        if (const auto *v = elem.find("kind"))
          slot.kind = static_cast<PhGraphPortKind>(v->asInt());
        if (const auto *v = elem.find("direction"))
          slot.direction = static_cast<PhGraphPortDirection>(v->asInt());
        if (const auto *v = elem.find("externalPortId"))
          slot.externalPortId = v->asString();
        if (const auto *v = elem.find("proxyPortId"))
          slot.proxyPortId = v->asString();
        group->restoreSlot(slot);
      }

    group->rebindInterface();
  }

  return graphNode;
}

PhArchive::Format formatForGraph(const std::string &path) {
  if (path.ends_with(".graph") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

} // namespace

PhArchive PhGraphArchive::saveNode(const PhGraphNode &node) {
  return saveNodeImpl(node, makeResolver(nullptr));
}

std::shared_ptr<PhGraphNode> PhGraphArchive::createNode(const PhArchive &node) {
  auto made = createNodeImpl(node, makeResolver(nullptr));
  if (auto *group = dynamic_cast<PhGroupNode *>(made.get());
      group && group->ownsContents())
    bindWires(group->container());
  return made;
}

std::shared_ptr<PhGraphNode>
PhGraphArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhSceneIdRemap::freshen(fresh);
  return createNode(fresh);
}

void PhGraphArchive::fillGroup(PhGroupNode &group, const PhArchive &graph) {
  fillContents(group, graph, makeResolver(nullptr));
  bindWires(group.container());
  for (auto *node : group.container().getNodes())
    if (auto *part = dynamic_cast<PhGraphReferenceNode *>(node))
      part->dropAbsentPins();
}

PhArchive PhGraphArchive::saveScene(const PhGraphScene &scene) {
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhArchive root =
      PhReflectionArchive::save(const_cast<PhGraphScene *>(&scene),
                                PhTypeRegistry::getType<PhGraphScene>(), &refs);
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed.
  root.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *node : scene.getNodes())
    nodes.push(saveNodeImpl(*node, refs));
  root["nodes"] = std::move(nodes);

  PhArchive conns = PhArchive::array();
  for (auto *c : scene.getConnections()) {
    if (PhTypeInfo *ct = c->getTypeInfo())
      conns.push(PhReflectionArchive::save(c, ct, &refs));
  }
  root["connections"] = std::move(conns);
  return root;
}

bool PhGraphArchive::loadScene(PhGraphScene &scene, const PhArchive &node,
                               PhAssetServer *as) {
  if (!node.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(as);
  PhReflectionArchive::load(&scene, PhTypeRegistry::getType<PhGraphScene>(),
                            node, &refs);

  while (scene.getNodeCount() > 0)
    scene.removeNode(scene.getNodes().front());

  if (const PhArchive *nodes = node.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto n = createNodeImpl(elem, refs))
        scene.addNode(std::move(n));

  if (const PhArchive *conns = node.find("connections");
      conns && conns->isArray())
    for (const auto &elem : conns->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.getObjectRef())
        scene.addConnection(std::static_pointer_cast<PhGraphConnection>(sp));
    }

  scene.rebindConnections();
  return true;
}

bool PhGraphArchive::saveToFile(const PhGraphScene &scene,
                                const std::string &path) {
  return PhArchiveFile::write(path, saveScene(scene), formatForGraph(path));
}

bool PhGraphArchive::loadFromFile(PhGraphScene &scene, const std::string &path,
                                  PhAssetServer *as) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, formatForGraph(path));
  if (!node)
    return false;
  return loadScene(scene, *node, as);
}

#include "graph/PhGraphArchive.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "graph/PhAbsentGraphNode.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"
#include "resource/PhResourceServer.hpp"
#include "serialization/PhIdRemap.hpp"
#include "serialization/PhReflectionArchive.hpp"

namespace {

PhArchiveRefResolver makeResolver(PhAssetServer *as) {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.objectRef())
      return std::static_pointer_cast<PhObject>(sp)->id();
    return {};
  };
  r.resolve = [as](const std::string &id, PhTypeInfo *type) -> PhVariant {
    if (id.empty())
      return {};
    auto *res = PhEngine::instance().findSubsystem<PhResourceServer>();
    PhAssetServer *assets =
        as ? as : PhEngine::instance().findSubsystem<PhAssetServer>();
    if (!res)
      return {};
    auto obj = res->findById(id);
    if (!obj && assets) {
      assets->openAssetById(id);
      obj = res->findById(id);
    }
    if (!obj)
      return {};
    return PhVariant::fromSharedPtr(std::static_pointer_cast<void>(obj),
                                    type ? &type->nativeTypeInfo()
                                         : &typeid(void));
  };
  return r;
}

// A node of a plugin that is not loaded, as the file had it, with what every
// node has (where it sits, how it is shown) as it is now. What the file did not
// say and nobody changed is left out: the node may begin otherwise (its name).
// Its pins follow, as any node's do.
PhArchive saveAbsentNode(const PhAbsentGraphNode &node,
                         const PhArchiveRefResolver &refs) {
  PhArchive n = node.archive();
  PhArchive now =
      PhReflectionArchive::save(const_cast<PhAbsentGraphNode *>(&node),
                                PhTypeRegistry::getType<PhGraphNode>(), &refs);
  PhAbsentGraphNode untouched{PhArchive::object()};
  const PhArchive begins = PhReflectionArchive::save(
      &untouched, PhTypeRegistry::getType<PhGraphNode>(), &refs);
  for (auto &[key, value] : now.members()) {
    const PhArchive *begin = begins.find(key);
    if (key != "__type" && (n.find(key) || !begin || value != *begin))
      n[key] = std::move(value);
  }
  return n;
}

// What stands for a node whose type nothing registers: its plugin is off for
// the project or not installed. Null for any other node that is not made.
std::shared_ptr<PhGraphNode> absentNode(const PhArchive &node,
                                        const PhArchiveRefResolver &refs) {
  const PhArchive *type = node.find("__type");
  if (!type || !type->isString() || PhTypeRegistry::findType(type->asString()))
    return nullptr;
  PH_LOG_WARN("Graph archive: no loaded plugin makes a {} -- it stands as an "
              "absent node, kept as saved, until its plugin is on",
              type->asString());
  auto absent = std::make_shared<PhAbsentGraphNode>(node);
  PhReflectionArchive::load(
      absent.get(), PhTypeRegistry::getType<PhGraphNode>(), node, &refs);
  return absent;
}

PhArchive saveNodeImpl(const PhGraphNode &node,
                       const PhArchiveRefResolver &refs) {
  PhTypeInfo *nodeType = node.typeInfo();
  if (!nodeType)
    nodeType = PhTypeRegistry::getType<PhGraphNode>();

  const auto *absent = dynamic_cast<const PhAbsentGraphNode *>(&node);
  PhArchive n = absent ? saveAbsentNode(*absent, refs)
                       : PhReflectionArchive::save(
                             const_cast<PhGraphNode *>(&node), nodeType, &refs);

  PhArchive ports = PhArchive::array();
  for (auto *p : node.allPorts()) {
    if (PhTypeInfo *pt = p->typeInfo()) {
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
  if (const auto *group = dynamic_cast<const PhContainerNode *>(&node);
      group && group->ownsContents()) {
    PhArchive nodes = PhArchive::array();
    for (auto *child : group->container().nodes())
      nodes.push(saveNodeImpl(*child, refs));
    n["nodes"] = std::move(nodes);

    PhArchive conns = PhArchive::array();
    for (auto *c : group->container().connections())
      if (PhTypeInfo *ct = c->typeInfo())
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
  return kind && PhVariantCast::convert<PhGraphPortKind>(kind->toVariant()) ==
                     PhGraphPortKind::Exec;
}

std::shared_ptr<PhGraphNode> createNodeImpl(const PhArchive &node,
                                            const PhArchiveRefResolver &refs);

void fillContents(PhContainerNode &group, const PhArchive &archive,
                  const PhArchiveRefResolver &refs) {
  if (const PhArchive *nodes = archive.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto child = createNodeImpl(elem, refs))
        group.addNode(std::move(child));

  if (const PhArchive *conns = archive.find("connections");
      conns && conns->isArray())
    for (const auto &elem : conns->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.objectRef())
        group.container().addConnection(
            std::static_pointer_cast<PhGraphConnection>(sp));
    }
}

// A wire's ends are in the container it is in.
void bindWires(PhGraphContainer &container) {
  for (auto *conn : container.connections()) {
    conn->setFromPort(container.findPortLocal(conn->fromPortId()));
    conn->setToPort(container.findPortLocal(conn->toPortId()));
  }
  for (auto *node : container.nodes())
    if (auto *group = dynamic_cast<PhContainerNode *>(node);
        group && group->ownsContents())
      bindWires(group->container());
}

std::shared_ptr<PhGraphNode> createNodeImpl(const PhArchive &node,
                                            const PhArchiveRefResolver &refs) {
  PhVariant nv = PhReflectionArchive::create(node, &refs);
  std::shared_ptr<PhGraphNode> graphNode;
  if (auto sp = nv.objectRef())
    graphNode = std::static_pointer_cast<PhGraphNode>(sp);
  else
    graphNode = absentNode(node, refs);
  if (!graphNode)
    return nullptr;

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
  for (auto *p : graphNode->allPorts()) {
    declared.push_back({p->name(), p->direction(), p->dataType(), p->kind()});
    graphNode->removePort(p);
  }

  if (const PhArchive *ports = node.find("ports"); ports && ports->isArray())
    for (PhArchive elem : ports->elements()) {
      if (isPulseCount(elem))
        elem.remove("value");
      PhVariant pv = PhReflectionArchive::create(elem, &refs);
      auto psp = pv.objectRef();
      if (!psp)
        continue;
      auto port = std::static_pointer_cast<PhGraphPort>(psp);
      for (auto &d : declared)
        if (!d.restored && d.name == port->name() &&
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
  if (auto *group = dynamic_cast<PhContainerNode *>(graphNode.get());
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

// Null while nothing registers its type.
std::shared_ptr<PhGraphNode> madeFrom(const PhAbsentGraphNode &absent) {
  const PhTypeInfo *type = PhTypeRegistry::findType(absent.absentType());
  if (!type || !type->isDerivedFrom(PhTypeRegistry::getType<PhGraphNode>()))
    return nullptr;
  return PhGraphArchive::createNode(PhGraphArchive::saveNode(absent));
}

size_t reviveIn(PhGraph &graph, PhGraphContainer &container,
                const std::string &groupId) {
  size_t revived = 0;
  const auto nodes = container.nodes();
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (auto *absent = dynamic_cast<PhAbsentGraphNode *>(nodes[i])) {
      auto made = madeFrom(*absent);
      if (!made)
        continue;
      // A pulse on its way to a pin that goes would arrive nowhere.
      for (const auto *port : absent->allPorts())
        graph.forgetPulses(port);
      graph.detachNodeFromGroup(groupId, absent);
      container.moveNode(graph.addNodeToGroup(groupId, std::move(made)), i);
      ++revived;
    } else if (auto *group = dynamic_cast<PhContainerNode *>(nodes[i]);
               group && group->ownsContents()) {
      revived += reviveIn(graph, group->container(), group->id());
    }
  }
  return revived;
}

size_t reviveValuesIn(const PhGraphContainer &container,
                      const PhArchiveRefResolver &refs) {
  size_t revived = 0;
  for (auto *node : container.nodes()) {
    revived += PhReflectionArchive::reviveAbsentValues(*node, &refs);
    if (auto *group = dynamic_cast<PhContainerNode *>(node);
        group && group->ownsContents())
      revived += reviveValuesIn(group->container(), refs);
  }
  return revived;
}

} // namespace

PhArchive PhGraphArchive::saveNode(const PhGraphNode &node) {
  return saveNodeImpl(node, makeResolver(nullptr));
}

std::shared_ptr<PhGraphNode> PhGraphArchive::createNode(const PhArchive &node) {
  auto made = createNodeImpl(node, makeResolver(nullptr));
  if (auto *group = dynamic_cast<PhContainerNode *>(made.get());
      group && group->ownsContents())
    bindWires(group->container());
  return made;
}

std::shared_ptr<PhGraphNode>
PhGraphArchive::instantiateNode(const PhArchive &node) {
  PhArchive fresh = node;
  PhIdRemap::freshen(fresh);
  return createNode(fresh);
}

void PhGraphArchive::fillGroup(PhContainerNode &group, const PhArchive &graph) {
  fillContents(group, graph, makeResolver(nullptr));
  bindWires(group.container());
  for (auto *node : group.container().nodes())
    if (auto *part = dynamic_cast<PhGraphPartNode *>(node))
      part->dropAbsentPins();
}

PhArchive PhGraphArchive::saveGraph(const PhGraph &graph) {
  PhArchiveRefResolver refs = makeResolver(nullptr);
  PhArchive root = PhReflectionArchive::save(
      const_cast<PhGraph *>(&graph), PhTypeRegistry::getType<PhGraph>(), &refs);
  // Named by its asset's file; a copy here would only go stale when the file
  // is renamed.
  root.remove("name");

  PhArchive nodes = PhArchive::array();
  for (auto *node : graph.nodes())
    nodes.push(saveNodeImpl(*node, refs));
  root["nodes"] = std::move(nodes);

  PhArchive conns = PhArchive::array();
  for (auto *c : graph.connections()) {
    if (PhTypeInfo *ct = c->typeInfo())
      conns.push(PhReflectionArchive::save(c, ct, &refs));
  }
  root["connections"] = std::move(conns);
  return root;
}

bool PhGraphArchive::loadGraph(PhGraph &graph, const PhArchive &archive,
                               PhAssetServer *as) {
  if (!archive.isObject())
    return false;
  PhArchiveRefResolver refs = makeResolver(as);
  PhReflectionArchive::load(&graph, PhTypeRegistry::getType<PhGraph>(), archive,
                            &refs);

  while (graph.nodeCount() > 0)
    graph.removeNode(graph.nodes().front());

  if (const PhArchive *nodes = archive.find("nodes"); nodes && nodes->isArray())
    for (const auto &elem : nodes->elements())
      if (auto n = createNodeImpl(elem, refs))
        graph.addNode(std::move(n));

  if (const PhArchive *conns = archive.find("connections");
      conns && conns->isArray())
    for (const auto &elem : conns->elements()) {
      PhVariant cv = PhReflectionArchive::create(elem, &refs);
      if (auto sp = cv.objectRef())
        graph.addConnection(std::static_pointer_cast<PhGraphConnection>(sp));
    }

  graph.rebindConnections();
  return true;
}

size_t PhGraphArchive::reviveAbsentNodes(PhGraph &graph) {
  const size_t revived = reviveIn(graph, graph.rootContainer(), {});
  // The wires know their ends by id, which the new pins have too.
  if (revived)
    graph.rebindConnections();
  return revived;
}

size_t PhGraphArchive::reviveAbsentValues(PhGraph &graph) {
  const PhArchiveRefResolver refs = makeResolver(nullptr);
  return PhReflectionArchive::reviveAbsentValues(graph, &refs) +
         reviveValuesIn(graph.rootContainer(), refs);
}

PhArchive::Format PhGraphArchive::formatFor(const std::string &path) {
  if (path.ends_with(".graph") || path.ends_with(".shadergraph") ||
      path.ends_with(".layershader") || path.ends_with(".particlegraph") ||
      path.ends_with(".shaderfunction") || path.ends_with(".geometrygraph") ||
      path.ends_with(".solidgraph") || path.ends_with(".prefab"))
    return PhArchive::Format::YAML;
  return PhArchive::inferFormat(path);
}

#include "graph/PhGraphHoles.hpp"

#include "PhEditor.hpp"
#include "graph/PhGraphRunView.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/graph/PhConnectGraphCommand.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhTextTemplate.hpp>
#include <graph/run/PhGraphRunServer.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

namespace {

using Object = std::map<std::string, PhVariant>;

constexpr int kDeepest = 5;
constexpr int kMostOfAPort = 60;

// What the pins of a graph had.
class Values {
  // Its values are of runs: a OneShot Graph Scene's, a Graph's model.
  bool _isOfRuns;
  std::unordered_map<std::string, PhVariant> _outputs; // of a node, by its id

public:
  explicit Values(const PhGraph &graph)
      : _isOfRuns(graph.execution() == PhGraphExecution::OneShot ||
                  graph.isModel()) {
    const auto *server = PhEditor::engine().findSubsystem<PhGraphRunServer>();
    if (!_isOfRuns || !server)
      return;
    // The run on the canvas, and in it the item. What that has no value for, a
    // branch not taken, has what it had in another item or in a run before.
    constexpr size_t kLooksBack = 5;
    const auto looked = PhGraphRunView::lookedAt(graph.getId());
    const auto take = [this, server](const std::string &runId,
                                     const std::string &item) {
      const auto steps = server->getSteps(runId);
      for (const auto &step : steps)
        if (step.item.empty() || step.item == item ||
            item.starts_with(step.item + "/"))
          _outputs.emplace(step.nodeId, step.outputs);
      for (const auto &step : steps)
        _outputs.emplace(step.nodeId, step.outputs);
    };
    if (!looked.runId.empty())
      take(looked.runId, looked.item);
    const auto runs = server->getRuns(graph.getId());
    for (size_t i = 0; i < std::min(runs.size(), kLooksBack); ++i)
      take(runs[i].id, i == 0 ? looked.item : std::string());
  }

  PhVariant of(const PhGraphPort &port) const {
    const PhGraphNode *node = port.getNode();
    if (const auto known = _outputs.find(node->getId());
        known != _outputs.end())
      return phValueAt(known->second, port.getName()).value_or(PhVariant());
    // A group's faces pass on what is wired to the other side.
    if (dynamic_cast<const PhGraphInterfaceNode *>(node)) {
      if (const auto *group = node->getParent(); group && !group->runsApart())
        if (const auto *slot = group->slotForPort(port.getId()))
          return wiredTo(*group, slot->externalPortId);
    } else if (const auto *group = dynamic_cast<const PhContainerNode *>(node);
               group && !group->runsApart()) {
      if (const auto *slot = group->slotForPort(port.getId());
          slot && group->outputAnchor())
        return wiredTo(*group->outputAnchor(), slot->proxyPortId);
    }
    return _isOfRuns ? PhVariant() : port.value();
  }

private:
  PhVariant wiredTo(const PhGraphNode &node, const std::string &input) const {
    if (const auto *container = node.owningContainer())
      for (const auto *wire : container->connectionsForNode(&node))
        if (wire->toPortId() == input && wire->fromPort())
          return of(*wire->fromPort());
    const auto *port = node.findPort(input);
    return port ? port->value() : PhVariant();
  }
};

const PhGraphPort *sourceOf(const PhGraphNode &node, const std::string &input) {
  if (const auto *container = node.owningContainer())
    for (const auto *wire : container->connectionsForNode(&node))
      if (wire->toPort() && wire->toPort()->getNode() == &node &&
          wire->toPort()->getName() == input)
        return wire->fromPort();
  return nullptr;
}

QString labelOf(const PhGraphPort &port) {
  return QString::fromStdString(port.getNode()->getName()) +
         QStringLiteral(" › ") + QString::fromStdString(port.getName());
}

// The nodes it could take from: those it is wired after, the nearest first,
// then the rest that do not come after it.
std::vector<const PhGraphNode *> nodesBefore(const PhGraphNode &node) {
  const auto *container = node.owningContainer();
  if (!container)
    return {};
  const auto reach = [&](bool isBack) {
    std::vector<const PhGraphNode *> found{&node};
    for (size_t i = 0; i < found.size(); ++i)
      for (const auto *wire : container->connectionsForNode(found[i])) {
        const auto *near = isBack ? wire->toPort() : wire->fromPort();
        const auto *far = isBack ? wire->fromPort() : wire->toPort();
        if (near && far && near->getNode() == found[i] &&
            std::ranges::find(found, far->getNode()) == found.end())
          found.push_back(far->getNode());
      }
    return found;
  };
  std::vector<const PhGraphNode *> before = reach(true);
  const auto after = reach(false);
  before.erase(before.begin());
  for (const auto *other : container->getNodes())
    if (std::ranges::find(before, other) == before.end() &&
        std::ranges::find(after, other) == after.end())
      before.push_back(other);
  return before;
}

// Whether a hole can ask for it: a key with a brace in it cannot be written.
bool isWritable(const std::string &path) {
  const auto holes = PhTextTemplate::holes("{{x" + path + "}}");
  return holes.size() == 1 && holes.front().path == path;
}

void offer(QVariantList &out, const QString &label, const QString &hole,
           const QString &portId, const std::string &path,
           const PhVariant &value, int deep, int &left) {
  if (left-- <= 0)
    return;
  out.append(QVariantMap{{"label", label + QString::fromStdString(path)},
                         {"hole", hole + QString::fromStdString(path)},
                         {"value", phPortValueText(value).left(200)},
                         {"port", portId},
                         {"path", QString::fromStdString(path)}});
  if (deep == 0)
    return;
  // The first of a list stands for the others.
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    if (!list->empty())
      offer(out, label, hole, portId, path + "[0]", list->front(), deep - 1,
            left);
  } else if (const auto object = value.getAs<Object>()) {
    for (const auto &[key, member] : *object)
      if (const std::string at = path + "." + key;
          isWritable(at) && phValueAt(value, key))
        offer(out, label, hole, portId, at, member, deep - 1, left);
  }
}

// "HTTP Request" -> "httpRequest".
std::string nameFrom(const std::string &words) {
  std::string name;
  bool startsWord = false;
  for (const char c : words) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x80 && !std::isalnum(u)) {
      startsWord = !name.empty();
      continue;
    }
    name += static_cast<char>(name.empty() ? std::tolower(u)
                              : startsWord ? std::toupper(u)
                                           : u);
    startsWord = false;
  }
  return name.empty() ? "value" : name;
}

// The name of a new hole for `port`: one that is wired to it already, or after
// what it is.
std::string holeNameFor(const PhGraphNode &node, const PhGraphPort &port,
                        const std::string &text) {
  const auto inText = PhTextTemplate::names(text);
  for (const auto *input : node.getInputs())
    if (input->isData() && sourceOf(node, input->getName()) == &port &&
        input->dataType() == "any")
      return input->getName();
  // These say nothing about what they carry.
  static const std::set<std::string, std::less<>> kPlain = {
      "value",  "result",   "results", "text", "json",
      "output", "response", "body",    "out"};
  const std::string base =
      nameFrom(kPlain.contains(port.getName()) ? port.getNode()->getName()
                                               : port.getName());
  std::string name = base;
  for (int n = 2;
       node.findInput(name) || std::ranges::find(inText, name) != inText.end();
       ++n)
    name = base + std::to_string(n);
  return name;
}

} // namespace

QVariantList PhGraphHoles::candidates(const PhGraphNode &node,
                                      const QString &text) {
  QVariantList out;
  const auto *graph = node.getGraph();
  if (!graph)
    return out;
  const Values values(*graph);
  const std::string written = text.toStdString();
  for (const auto *before : nodesBefore(node))
    for (const auto *port : before->getOutputs()) {
      if (!port->isData() || port->dataType() == "signal")
        continue;
      int left = kMostOfAPort;
      offer(out, labelOf(*port),
            QString::fromStdString(holeNameFor(node, *port, written)),
            QString::fromStdString(port->getId()), {}, values.of(*port),
            kDeepest, left);
    }
  return out;
}

QVariantMap PhGraphHoles::describe(const PhGraphNode &node,
                                   const QString &text) {
  const auto *graph = node.getGraph();
  if (!graph)
    return {};
  const Values values(*graph);
  const std::string written = text.toStdString();
  std::map<std::string, PhVariant> byName;
  for (const auto &name : PhTextTemplate::names(written)) {
    const auto *source = sourceOf(node, name);
    const auto *pin = node.findInput(name);
    byName[name] = source ? values.of(*source)
                   : pin  ? pin->value()
                          : PhVariant();
  }
  QVariantList holes;
  std::set<std::string> told;
  for (const auto &hole : PhTextTemplate::holes(written)) {
    if (!told.insert(hole.name + hole.path).second)
      continue;
    const auto *source = sourceOf(node, hole.name);
    const PhVariant &whole = byName[hole.name];
    const auto value = phValueAt(whole, hole.path);
    const char *state = whole.isValid() ? (value ? "ok" : "missing")
                        : source        ? "unknown"
                                        : "unwired";
    holes.append(QVariantMap{
        {"hole", QString::fromStdString(hole.name + hole.path)},
        {"source", source ? labelOf(*source) + QString::fromStdString(hole.path)
                          : QString()},
        {"value", value ? phPortValueText(*value).left(500) : QString()},
        {"state", QString::fromLatin1(state)}});
  }
  return {
      {"filled",
       QString::fromStdString(PhTextTemplate::fill(
           written, [&](const std::string &name) { return byName[name]; }))},
      {"holes", holes},
      {"isLive",
       graph->execution() != PhGraphExecution::OneShot && !graph->isModel()}};
}

QVariantMap PhGraphHoles::insert(PhGraphNode &node, PhCommandServer &commands,
                                 const QString &property, const QString &text,
                                 int start, int end, const QString &portId,
                                 const QString &path) {
  PhGraph *graph = node.getGraph();
  const auto *container = node.owningContainer();
  auto *from =
      container ? container->findPortLocal(portId.toStdString()) : nullptr;
  if (!graph || !from || node.isLockedInHierarchy())
    return {};
  const std::string name = holeNameFor(node, *from, text.toStdString());
  const QString hole = QStringLiteral("{{") + QString::fromStdString(name) +
                       path + QStringLiteral("}}");
  const QString now = text.left(start) + hole + text.mid(end);
  const std::string group =
      node.getParent() ? node.getParent()->getId() : std::string();

  PhCommandGroupScope scope(&commands, 2, "Insert Value");
  commands.execute(std::make_unique<PhSetPropertyCommand>(
      &node, property.toStdString(), PhVariant(now.toStdString())));
  if (auto *to = node.findInput(name); to && sourceOf(node, name) != from)
    commands.execute(
        std::make_unique<PhConnectGraphCommand>(graph, from, to, group));
  return {{"text", now}, {"cursor", start + hole.size()}};
}

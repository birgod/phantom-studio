#include "graph/run/PhGraphConversion.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGroupNode.hpp"
#include "graph/nodes/flow/PhForEachNode.hpp"
#include "graph/nodes/flow/PhStateMachineNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "resource/graph/PhGraphModelResource.hpp"
#include "resource/graph/PhShaderFunctionResource.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <map>
#include <vector>

namespace {

std::shared_ptr<const PhGraphDefinition>
definitionOf(const PhGraphPartNode &part) {
  return PhEngine::instance().getSubsystem<PhGraphRunServer>().library().latest(
      part.asset());
}

} // namespace

std::string phDeclaredName(std::string name,
                           const std::vector<std::string> &taken) {
  for (char &c : name)
    if (c == '(' || c == '=' || c == ':')
      c = ' ';
  // As the line is read: trimmed.
  const size_t first = name.find_first_not_of(' ');
  name = first == std::string::npos
             ? std::string("value")
             : name.substr(first, name.find_last_not_of(' ') - first + 1);
  const auto isTaken = [&](const std::string &candidate) {
    return std::ranges::find(taken, candidate) != taken.end();
  };
  if (!isTaken(name))
    return name;
  for (int n = 2;; ++n)
    if (const std::string numbered = name + " " + std::to_string(n);
        !isTaken(numbered))
      return numbered;
}

std::string phWhyNotUnpack(const PhGraphPartNode &part) {
  if (part.asset().empty())
    return "\"" + part.name() + "\" has no graph";
  return definitionOf(part)->error;
}

std::shared_ptr<PhGroupNode> phUnpackGraph(const PhGraphPartNode &part) {
  if (!phWhyNotUnpack(part).empty())
    return nullptr;
  const auto definition = definitionOf(part);
  // Its Graph as it is: a Group is written as a Graph is.
  auto group = std::make_shared<PhGroupNode>(part.name());
  group->setMode(part.mode());
  group->clearContents();
  PhArchive archive = definition->archive;
  PhIdRemap::freshen(archive);
  PhGraphArchive::fillGroup(*group, archive);
  group->rebindInterface();
  return group;
}

namespace {

// Which of the group's inputs has the list, by its place among the slots.
size_t listSlotOf(const PhContainerNode &group) {
  const auto &slots = group.interfaceSlots();
  size_t listed = slots.size();
  size_t only = slots.size();
  int inputs = 0;
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slots[i].direction != PhGraphPortDirection::Input ||
        slots[i].kind != PhGraphPortKind::Data)
      continue;
    only = i;
    ++inputs;
    const auto *port = group.findPort(slots[i].externalPortId);
    if (listed == slots.size() && port &&
        port->value().getAs<std::vector<PhVariant>>())
      listed = i;
  }
  return listed < slots.size() ? listed : inputs == 1 ? only : slots.size();
}

} // namespace

std::shared_ptr<PhForEachNode> phForEachOf(const PhGroupNode &group,
                                           PhForEachPins &pins) {
  const auto copy = std::dynamic_pointer_cast<PhGroupNode>(
      PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(group)));
  if (!copy)
    return nullptr;
  auto each = std::make_shared<PhForEachNode>();
  if (group.name() != PhGroupNode().name())
    each->setName(group.name());
  PhGraphInterfaceNode *in = each->inputAnchor();
  PhGraphInterfaceNode *out = each->outputAnchor();
  const auto isEnd = [](const PhGraphNode *node) {
    return dynamic_cast<const PhGraphInputNode *>(node) ||
           dynamic_cast<const PhGraphOutputNode *>(node);
  };
  for (const auto *node : copy->container().nodes()) {
    if (dynamic_cast<const PhGraphInputNode *>(node))
      in->setPosition(node->position());
    else if (dynamic_cast<const PhGraphOutputNode *>(node))
      out->setPosition(node->position());
  }

  const size_t list = listSlotOf(group);
  const auto &slots = copy->interfaceSlots();
  const auto isResult = [](const PhGraphInterfaceSlot &slot) {
    return slot.direction == PhGraphPortDirection::Output &&
           slot.kind == PhGraphPortKind::Data;
  };
  const bool hasOneResult = std::ranges::count_if(slots, isResult) == 1;
  // What stands inside for each of the group's pins: its Graph Input's by the
  // port, every Graph Output's by the name.
  std::map<std::string, PhGraphPort *> starts;
  std::map<std::string, PhGraphPort *> ends;
  for (size_t i = 0; i < slots.size(); ++i) {
    const auto &slot = slots[i];
    const bool isInput = slot.direction == PhGraphPortDirection::Input;
    const bool isExec = slot.kind == PhGraphPortKind::Exec;
    std::string &pin = (isInput ? pins.inputs : pins.outputs)[slot.name];
    PhGraphPort *inside = nullptr;
    if (isInput && isExec) {
      pin = "start";
      inside = in->findOutput("each");
    } else if (isExec) {
      pin = slot.name == "failed" ? "failed" : "done";
    } else if (i == list) {
      pin = "items";
      inside = in->findOutput("item");
    } else if (!isInput && hasOneResult) {
      pin = "results";
      inside = out->findInput("result");
    } else {
      pin = slot.name;
      const auto id = each->addSlot(slot.direction, slot.name, slot.dataType);
      inside = each->proxyPort(*each->findSlot(id));
    }
    if (isInput)
      starts[slot.proxyPortId] = inside;
    else
      ends[slot.name] = inside;
  }

  struct Wire {
    PhGraphPort *from;
    PhGraphPort *to;
    std::vector<PhVector2f> points;
  };
  std::vector<Wire> wires;
  for (const auto *wire : copy->container().connections()) {
    PhGraphPort *from = wire->fromPort();
    PhGraphPort *to = wire->toPort();
    if (!from || !to)
      continue;
    // What is not one of its pins inside -- "started", "finish" -- has no
    // place in a For Each.
    if (isEnd(from->node())) {
      const auto start = starts.find(from->id());
      from = start != starts.end() ? start->second : nullptr;
    }
    if (isEnd(to->node())) {
      const auto end = ends.find(to->name());
      to = end != ends.end() ? end->second : nullptr;
    }
    if (from && to)
      wires.push_back({from, to, wire->points()});
  }
  for (auto *node : copy->container().nodes())
    if (!isEnd(node))
      each->addNode(copy->detachNode(node));
  for (const auto &[from, to, points] : wires)
    if (auto *wire = each->container().connect(from, to))
      wire->setPoints(points);
  return each;
}

namespace {

// A Group is written as a Graph is already: what is in it, as it is.
PhArchive extractGroup(PhGroupNode &part, PhGraph &graph) {
  struct Wire {
    PhGraphPort *from;
    PhGraphPort *to;
    std::vector<PhVector2f> points;
  };
  std::vector<Wire> wires;
  for (const auto *wire : part.container().connections())
    wires.push_back({wire->fromPort(), wire->toPort(), wire->points()});
  for (auto *node : part.container().nodes())
    if (!dynamic_cast<PhGraphInterfaceNode *>(node))
      graph.addNode(part.detachNode(node));
  for (const auto &[from, to, points] : wires)
    if (from && to)
      if (auto *wire = graph.connect(from, to))
        wire->setPoints(points);
  return PhGraphArchive::saveGraph(graph);
}

// A State Machine is not, as its states would all go at once: a Graph that
// has it, taking and giving what it does.
PhArchive extractMachine(std::shared_ptr<PhStateMachineNode> machine,
                         PhGraph &graph) {
  std::vector<std::string> inputLines, outputLines;
  for (auto *node : machine->container().nodes()) {
    if (const auto *inner = dynamic_cast<PhGraphInputNode *>(node);
        inner && inputLines.empty())
      inputLines = inner->parameters();
    if (const auto *inner = dynamic_cast<PhGraphOutputNode *>(node))
      for (const auto &line : inner->results())
        if (std::ranges::find(outputLines, line) == outputLines.end())
          outputLines.push_back(line);
  }
  auto input = std::make_shared<PhGraphInputNode>();
  input->setParameters(inputLines);
  input->setPosition(
      {machine->position().x() - 320.0f, machine->position().y()});
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setResults(outputLines);
  output->setPosition(
      {machine->position().x() + 320.0f, machine->position().y()});
  auto *in = graph.addNode(input);
  auto *it = graph.addNode(machine);
  auto *out = graph.addNode(output);
  graph.connectByPortNames(in, "started", it, "start");
  // A failure it does not take up is the graph's.
  graph.connectByPortNames(it, "done", out, "finish");
  for (const auto &parameter : machine->signature().inputs)
    graph.connectByPortNames(in, parameter.name, it, parameter.name);
  for (const auto &parameter : machine->signature().outputs)
    graph.connectByPortNames(it, parameter.name, out, parameter.name);
  return PhGraphArchive::saveGraph(graph);
}

} // namespace

PhArchive phExtractGraph(const PhContainerNode &group) {
  const auto copy = std::dynamic_pointer_cast<PhContainerNode>(
      PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(group)));
  PhGraph graph;
  if (!group.isPlayed())
    graph.setFamily(PhShaderFunctionResource::kFamily);
  if (!copy)
    return PhGraphArchive::saveGraph(graph);
  if (auto machine = std::dynamic_pointer_cast<PhStateMachineNode>(copy))
    return extractMachine(std::move(machine), graph);
  if (auto *group = dynamic_cast<PhGroupNode *>(copy.get()))
    return extractGroup(*group, graph);
  return PhGraphArchive::saveGraph(graph);
}

std::string phWhyNotCreateGraphAsset(const std::string &assetPath) {
  if (!assetPath.ends_with(".asset"))
    return "\"" + assetPath + "\" does not end in .asset";
  const auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return "there are no assets here";
  return assets->findByPath(assetPath)
             ? "there is already an asset at " + assetPath
             : std::string();
}

std::string phCreateGraphAsset(const std::string &assetPath,
                               const PhArchive &graph,
                               const std::string &family) {
  auto &engine = PhEngine::instance();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!assets ||
      !assets->createAsset(PhGraphLibrary::assetTypeFor(family), assetPath))
    return {};
  const PhAsset *asset = assets->findByPath(assetPath);
  // The Graph writes its own file, and what was open on its empty one follows.
  const auto model = std::dynamic_pointer_cast<PhGraphModelResource>(
      assets->openAsset(assetPath));
  if (!asset || !model)
    return {};
  model->setModel(graph);
  if (!model->saveSource())
    return {};
  return asset->id;
}

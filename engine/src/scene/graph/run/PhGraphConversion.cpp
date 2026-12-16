#include "scene/graph/run/PhGraphConversion.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/flow/PhForEachNode.hpp"
#include "scene/graph/nodes/flow/PhStateMachineNode.hpp"
#include "scene/graph/nodes/flow/PhStateNode.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"
#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "scene/graph/run/PhGraphLibrary.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <map>
#include <vector>

namespace {

// A declaration's line ends its name at these.
std::string declaredName(std::string name,
                         const std::map<std::string, std::string> &taken) {
  for (char &c : name)
    if (c == '(' || c == '=' || c == ':')
      c = ' ';
  if (name.find_first_not_of(' ') == std::string::npos)
    name = "value";
  const auto isTaken = [&](const std::string &candidate) {
    return std::ranges::any_of(
        taken, [&](const auto &entry) { return entry.second == candidate; });
  };
  if (!isTaken(name))
    return name;
  for (int n = 2;; ++n)
    if (const std::string numbered = name + " " + std::to_string(n);
        !isTaken(numbered))
      return numbered;
}

std::shared_ptr<const PhGraphDefinition>
definitionOf(const PhGraphReferenceNode &part) {
  return PhEngine::getInstance()
      .getSubsystem<PhGraphRunServer>()
      .library()
      .latest(part.asset());
}

} // namespace

std::string phWhyNotUnpack(const PhGraphReferenceNode &part) {
  if (part.asset().empty())
    return "\"" + part.getName() + "\" has no graph";
  const auto definition = definitionOf(part);
  if (!definition->error.empty())
    return definition->error;
  return definition->execution != PhGraphExecution::Continuous
             ? "\"" + definition->name +
                   "\" runs on its own, from its start to its end: there is "
                   "nothing to put in this graph"
             : std::string();
}

std::shared_ptr<PhGroupNode> phUnpackGraph(const PhGraphReferenceNode &part) {
  if (!phWhyNotUnpack(part).empty())
    return nullptr;
  const auto definition = definitionOf(part);

  auto group = std::make_shared<PhGroupNode>(part.getName());
  PhArchive archive = definition->archive;
  PhSceneIdRemap::freshen(archive);
  PhGraphArchive::fillGroup(*group, archive);

  const auto addFaces = [&](PhGraphPortDirection direction,
                            const std::vector<PhGraphParameter> &parameters) {
    for (const auto &parameter : parameters) {
      const auto id = group->addSlot(
          direction, parameter.name, parameter.type,
          parameter.isExec() ? PhGraphPortKind::Exec : PhGraphPortKind::Data);
      if (direction == PhGraphPortDirection::Input &&
          parameter.fallback.isValid())
        group->findPort(group->findSlot(id)->externalPortId)
            ->setValue(parameter.fallback);
    }
  };
  addFaces(PhGraphPortDirection::Input, definition->signature.inputs);
  addFaces(PhGraphPortDirection::Output, definition->signature.outputs);

  PhGraphContainer &container = group->container();
  std::vector<PhGraphNode *> ends;
  for (auto *node : container.getNodes()) {
    const bool input = dynamic_cast<PhGraphInputNode *>(node) != nullptr;
    if (!input && !dynamic_cast<PhGraphOutputNode *>(node))
      continue;
    ends.push_back(node);
    (input ? group->inputAnchor() : group->outputAnchor())
        ->setPosition(node->position());
    for (auto *wire : container.connectionsForNode(node)) {
      if (input) {
        if (auto *pin =
                group->inputAnchor()->findOutput(wire->fromPort()->getName()))
          container.connect(pin, wire->toPort());
      } else if (auto *pin = group->outputAnchor()->findInput(
                     wire->toPort()->getName())) {
        container.connect(wire->fromPort(), pin);
      }
    }
  }
  for (auto *node : ends)
    group->removeNode(node);
  return group;
}

namespace {

// Which of the group's inputs has the list, by its place among the slots.
size_t listSlotOf(const PhGroupNode &group) {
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
  if (group.getName() != PhGroupNode().getName())
    each->setName(group.getName());
  PhGraphInterfaceNode *in = each->inputAnchor();
  PhGraphInterfaceNode *out = each->outputAnchor();
  in->setPosition(copy->inputAnchor()->position());
  out->setPosition(copy->outputAnchor()->position());

  const size_t list = listSlotOf(group);
  const auto &slots = copy->interfaceSlots();
  const auto isResult = [](const PhGraphInterfaceSlot &slot) {
    return slot.direction == PhGraphPortDirection::Output &&
           slot.kind == PhGraphPortKind::Data;
  };
  const bool hasOneResult = std::ranges::count_if(slots, isResult) == 1;
  // What stands inside for each of the group's pins.
  std::map<std::string, PhGraphPort *> ends;
  for (size_t i = 0; i < slots.size(); ++i) {
    const auto &slot = slots[i];
    const bool isInput = slot.direction == PhGraphPortDirection::Input;
    const bool isExec = slot.kind == PhGraphPortKind::Exec;
    std::string &pin = (isInput ? pins.inputs : pins.outputs)[slot.name];
    if (isInput && isExec) {
      pin = "start";
      ends[slot.proxyPortId] = in->findOutput("each");
    } else if (isExec) {
      pin = slot.name == "failed" ? "failed" : "done";
    } else if (i == list) {
      pin = "items";
      ends[slot.proxyPortId] = in->findOutput("item");
    } else if (!isInput && hasOneResult) {
      pin = "results";
      ends[slot.proxyPortId] = out->findInput("result");
    } else {
      pin = slot.name;
      const auto id = each->addSlot(slot.direction, slot.name, slot.dataType);
      ends[slot.proxyPortId] = each->proxyPort(*each->findSlot(id));
    }
  }

  std::vector<std::pair<PhGraphPort *, PhGraphPort *>> wires;
  for (const auto *wire : copy->container().getConnections()) {
    PhGraphPort *from = wire->fromPort();
    PhGraphPort *to = wire->toPort();
    if (from && from->getNode() == copy->inputAnchor())
      from = ends[from->getId()];
    if (to && to->getNode() == copy->outputAnchor())
      to = ends[to->getId()];
    if (from && to)
      wires.emplace_back(from, to);
  }
  for (auto *node : copy->container().getNodes())
    if (!dynamic_cast<PhGraphInterfaceNode *>(node))
      each->addNode(copy->detachNode(node));
  for (const auto &[from, to] : wires)
    each->container().connect(from, to);
  return each;
}

namespace {

// A State is a Task graph already: what is in it, as it is.
PhArchive extractState(PhStateNode &state, PhGraphScene &scene) {
  scene.setExecution(PhGraphExecution::Task);
  std::vector<std::pair<PhGraphPort *, PhGraphPort *>> wires;
  for (const auto *wire : state.container().getConnections())
    wires.emplace_back(wire->fromPort(), wire->toPort());
  for (auto *node : state.container().getNodes())
    if (!dynamic_cast<PhGraphInterfaceNode *>(node))
      scene.addNode(state.detachNode(node));
  for (const auto &[from, to] : wires)
    if (from && to)
      scene.connect(from, to);
  return scene.saveArchive();
}

// A State Machine is not, as its states would all go at once: a Task graph
// that has it, taking and giving what it does.
PhArchive extractMachine(std::shared_ptr<PhStateMachineNode> machine,
                         PhGraphScene &scene) {
  scene.setExecution(PhGraphExecution::Task);
  std::vector<std::string> inputLines, outputLines;
  for (auto *node : machine->container().getNodes()) {
    if (const auto *inner = dynamic_cast<PhGraphInputNode *>(node);
        inner && inputLines.empty())
      inputLines = inner->inputs();
    if (const auto *inner = dynamic_cast<PhGraphOutputNode *>(node))
      for (const auto &line : inner->outputs())
        if (std::ranges::find(outputLines, line) == outputLines.end())
          outputLines.push_back(line);
  }
  auto input = std::make_shared<PhGraphInputNode>();
  input->setInputs(inputLines);
  input->setPosition(
      {machine->position().x() - 320.0f, machine->position().y()});
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setOutputs(outputLines);
  output->setPosition(
      {machine->position().x() + 320.0f, machine->position().y()});
  auto *in = scene.addNode(input);
  auto *it = scene.addNode(machine);
  auto *out = scene.addNode(output);
  scene.connectByPortNames(in, "started", it, "start");
  // A failure it does not take up is the graph's.
  scene.connectByPortNames(it, "done", out, "finish");
  for (const auto &parameter : machine->signature().inputs)
    scene.connectByPortNames(in, parameter.name, it, parameter.name);
  for (const auto &parameter : machine->signature().outputs)
    scene.connectByPortNames(it, parameter.name, out, parameter.name);
  return scene.saveArchive();
}

} // namespace

PhArchive phExtractGraph(const PhGroupNode &group) {
  const auto copy = std::dynamic_pointer_cast<PhGroupNode>(
      PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(group)));
  PhGraphScene scene;
  // As a new scene asset is: opened, it waits to be played.
  scene.setAutoStart(false);
  if (!copy)
    return scene.saveArchive();
  if (auto machine = std::dynamic_pointer_cast<PhStateMachineNode>(copy))
    return extractMachine(std::move(machine), scene);
  if (auto *state = dynamic_cast<PhStateNode *>(copy.get()))
    return extractState(*state, scene);

  // The pins' names as the two nodes declare them, by slot.
  std::map<std::string, std::string> inputs, outputs;
  std::vector<std::string> inputLines, outputLines;
  for (const auto &slot : copy->interfaceSlots()) {
    const bool input = slot.direction == PhGraphPortDirection::Input;
    auto &names = input ? inputs : outputs;
    const std::string name = declaredName(slot.name, names);
    names[slot.proxyPortId] = name;
    (input ? inputLines : outputLines)
        .push_back(
            name + " (" +
            (slot.kind == PhGraphPortKind::Exec ? "pulse" : slot.dataType) +
            ")");
  }
  auto input = std::make_shared<PhGraphInputNode>();
  input->setInputs(inputLines);
  input->setPosition(copy->inputAnchor()->position());
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setOutputs(outputLines);
  output->setPosition(copy->outputAnchor()->position());

  struct Wire {
    PhGraphPort *from;
    PhGraphPort *to;
  };
  std::vector<Wire> wires;
  for (const auto *wire : copy->container().getConnections()) {
    Wire ends{wire->fromPort(), wire->toPort()};
    if (!ends.from || !ends.to)
      continue;
    if (const auto name = inputs.find(ends.from->getId()); name != inputs.end())
      ends.from = input->findOutput(name->second);
    if (const auto name = outputs.find(ends.to->getId()); name != outputs.end())
      ends.to = output->findInput(name->second);
    wires.push_back(ends);
  }
  scene.addNode(input);
  for (auto *node : copy->container().getNodes())
    if (!dynamic_cast<PhGraphInterfaceNode *>(node))
      scene.addNode(copy->detachNode(node));
  scene.addNode(output);
  for (const auto &wire : wires)
    scene.connect(wire.from, wire.to);
  return scene.saveArchive();
}

std::string phWhyNotCreateGraphAsset(const std::string &assetPath) {
  if (!assetPath.ends_with(".asset"))
    return "\"" + assetPath + "\" does not end in .asset";
  const auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets)
    return "there are no assets here";
  return assets->getByPath(assetPath)
             ? "there is already an asset at " + assetPath
             : std::string();
}

std::string phCreateGraphAsset(const std::string &assetPath,
                               const PhArchive &graph) {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets || !assets->createAsset("GraphScene", assetPath))
    return {};
  const PhAsset *asset = assets->getByPath(assetPath);
  if (!asset)
    return {};
  const std::string file = PhAssetServer::resolveSource(*asset);
  if (!PhArchiveFile::write(file, graph, PhArchive::inferFormat(file)))
    return {};
  return asset->id;
}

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

PhArchive phExtractGraph(const PhGroupNode &group) {
  const auto copy = std::dynamic_pointer_cast<PhGroupNode>(
      PhGraphArchive::instantiateNode(PhGraphArchive::saveNode(group)));
  PhGraphScene scene;
  // As a new scene asset is: opened, it waits to be played.
  scene.setAutoStart(false);
  if (!copy)
    return scene.saveArchive();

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

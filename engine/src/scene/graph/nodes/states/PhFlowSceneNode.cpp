#include "scene/graph/nodes/states/PhFlowSceneNode.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/graph/PhSceneFlow.hpp"

#include <algorithm>
#include <utility>

namespace {

constexpr const char *kUnnamed = "Scene";

bool isInput(PhScenePinKind kind) { return kind == PhScenePinKind::Input; }

const char *defaultName(PhScenePinKind kind) {
  switch (kind) {
  case PhScenePinKind::Canvas:
    return "Canvas";
  case PhScenePinKind::Camera:
    return "Camera";
  case PhScenePinKind::Input:
    break;
  }
  return "Input";
}

// What a scene is called, without where it is in the project.
std::string nameOf(const std::string &sceneAsset) {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  const auto asset = director && !sceneAsset.empty()
                         ? director->findSceneAsset(sceneAsset)
                         : std::nullopt;
  return asset ? asset->label.substr(asset->label.find_last_of('/') + 1)
               : std::string(kUnnamed);
}

} // namespace

PhFlowSceneNode::PhFlowSceneNode() : PhSceneFlowNode(kUnnamed) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
}

void PhFlowSceneNode::setSceneAsset(const std::string &scene) {
  if (_scene == scene)
    return;
  const std::string former = std::exchange(_scene, scene);
  // Out of a graph it is being read from a file, which says its name.
  if (graph() && (name() == kUnnamed || name() == nameOf(former)))
    setName(nameOf(scene));
  notifyPropertyChanged("scene");
}

std::string PhFlowSceneNode::sceneOptions() const {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  const std::string scenes =
      director ? director->sceneOptions() : std::string();
  // The leading blank is the empty id: none yet.
  return scenes.empty() ? scenes : "\n" + scenes;
}

void PhFlowSceneNode::setPins(const std::vector<PhFlowScenePin> &pins) {
  if (_pins == pins)
    return;
  _pins = pins;
  notifyPropertyChanged("pins");
}

const PhFlowScenePin *PhFlowSceneNode::pinOf(const PhGraphPort &port) const {
  const auto it = std::ranges::find_if(_pins, [&](const PhFlowScenePin &pin) {
    return isInput(pin.kind) == port.isInput() && pin.name == port.name();
  });
  return it != _pins.end() ? &*it : nullptr;
}

PhSceneWireSync PhFlowSceneNode::syncOf(const std::string &input) const {
  const PhGraphPort *port = findInput(input);
  const PhFlowScenePin *pin = port ? pinOf(*port) : nullptr;
  return pin ? pin->sync : PhSceneWireSync::Auto;
}

void PhFlowSceneNode::setSync(const std::string &input, PhSceneWireSync sync) {
  std::vector<PhFlowScenePin> pins = _pins;
  for (PhFlowScenePin &pin : pins)
    if (isInput(pin.kind) && pin.name == input)
      pin.sync = sync;
  setPins(pins);
}

PhGraphPort *PhFlowSceneNode::portOf(const PhFlowScenePin &pin) const {
  return isInput(pin.kind) ? findInput(pin.name) : findOutput(pin.name);
}

bool PhFlowSceneNode::isWired(const PhGraphPort &port) const {
  const PhGraphContainer *around = owningContainer();
  return around &&
         std::ranges::any_of(around->connections(),
                             [&](const PhGraphConnection *wire) {
                               return wire->fromPortId() == port.id() ||
                                      wire->toPortId() == port.id();
                             });
}

void PhFlowSceneNode::follow(const std::vector<PhScenePin> &now) {
  std::vector<PhFlowScenePin> pins = _pins;
  bool isChanged = false;
  const auto known = [&](const PhScenePin &each) {
    return std::ranges::find_if(pins, [&](const PhFlowScenePin &pin) {
      return pin.objectId == each.objectId &&
             isInput(pin.kind) == isInput(each.kind);
    });
  };
  const auto isThere = [&](const PhFlowScenePin &pin) {
    return std::ranges::any_of(now, [&](const PhScenePin &each) {
      return pin.objectId == each.objectId &&
             isInput(pin.kind) == isInput(each.kind);
    });
  };

  // One of that name in the place of what is gone: the scene is another, or it
  // was made anew in it.
  for (PhFlowScenePin &pin : pins)
    if (!isThere(pin))
      for (const PhScenePin &each : now)
        if (each.name == pin.name && isInput(each.kind) == isInput(pin.kind) &&
            known(each) == pins.end()) {
          pin.objectId = each.objectId;
          pin.kind = each.kind;
          break;
        }

  std::vector<std::string> absent;
  std::erase_if(pins, [&](const PhFlowScenePin &pin) {
    if (isThere(pin))
      return false;
    PhGraphPort *port = portOf(pin);
    if (port && isWired(*port)) {
      absent.push_back(pin.name);
      return false;
    }
    if (port)
      _former[{isInput(pin.kind), pin.objectId}] = detachPort(port);
    return true;
  });
  // Ports that stand for nothing any more: an undone edit brought them back.
  for (PhGraphPort *port : allPorts())
    if (std::ranges::none_of(
            pins,
            [&](const PhFlowScenePin &pin) { return portOf(pin) == port; }) &&
        std::ranges::none_of(now,
                             [&](const PhScenePin &each) {
                               return each.name == port->name() &&
                                      isInput(each.kind) == port->isInput();
                             }) &&
        !isWired(*port)) {
      removePort(port);
      isChanged = true;
    }

  for (const PhScenePin &each : now) {
    const auto it = known(each);
    PhGraphPort *own = it != pins.end() ? portOf(*it) : nullptr;
    const std::string wanted =
        each.name.empty() ? defaultName(each.kind) : each.name;
    // Two of one name in the scene are two here.
    std::string name = wanted;
    for (int count = 2;; ++count) {
      PhGraphPort *taken =
          isInput(each.kind) ? findInput(name) : findOutput(name);
      if (!taken || taken == own)
        break;
      // One that nothing is recorded of is this one's: an undone edit brought
      // it back.
      if (!own && std::ranges::none_of(pins, [&](const PhFlowScenePin &pin) {
            return portOf(pin) == taken;
          })) {
        own = taken;
        break;
      }
      name = wanted + " " + std::to_string(count);
    }
    if (!own) {
      if (auto former = _former.extract({isInput(each.kind), each.objectId})) {
        former.mapped()->setName(name);
        addPort(std::move(former.mapped()));
      } else if (isInput(each.kind)) {
        addDataInput(name, kPicture);
      } else {
        addDataOutput(name, kPicture);
      }
      isChanged = true;
    } else if (own->name() != name) {
      own->setName(name);
      isChanged = true;
    }
    if (it != pins.end()) {
      it->name = name;
      it->kind = each.kind;
    } else {
      pins.push_back({each.kind, name, each.objectId, PhSceneWireSync::Auto});
    }
  }

  isChanged |= std::exchange(_absent, absent) != absent;
  if (pins != _pins)
    setPins(pins);
  else if (isChanged)
    notifyPropertyChanged("pins");
}

PhFlowProgramNode::PhFlowProgramNode() : PhSceneFlowNode("Program") {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addDataInput("picture", PhFlowSceneNode::kPicture);
}

PH_REGISTRATION {
  PhEnum<PhScenePinKind>("ScenePinKind")
      .module("SceneGraph")
      .value("Canvas", PhScenePinKind::Canvas)
      .value("Camera", PhScenePinKind::Camera)
      .value("Input", PhScenePinKind::Input);

  PhType<PhFlowScenePin>("FlowScenePin")
      .module("SceneGraph")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "What a pin of a Scene node stands for in the scene.")
      .property("kind", &PhFlowScenePin::kind)
      .property("name", &PhFlowScenePin::name)
      .property("objectId", &PhFlowScenePin::objectId)
      .meta(PhMeta::Description,
            "The node of a canvas, or the component of a camera or a Scene "
            "Input.")
      .property("sync", &PhFlowScenePin::sync)
      .meta(PhMeta::Description,
            "Of an input: whether the scene waits for the picture's scene in "
            "each step. Auto: where the two run at one rate and do not use "
            "each other's pictures. Wait: wherever it can. Latest: never.");

  PhType<PhFlowSceneNode>("FlowSceneNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::GraphFamily, PhSceneFlow::kInsideFamily)
      .typeMeta(PhMeta::Label, "Scene")
      .typeMeta(
          PhMeta::Description,
          "A scene inside a Scene State or an Always On. Its outputs are the "
          "scene's canvases and cameras, its inputs the Scene Inputs in it: "
          "wire the one to the other, and that scene draws with this one's "
          "picture while the state is on.")
      .property("scene", &PhFlowSceneNode::sceneAsset,
                &PhFlowSceneNode::setSceneAsset)
      .meta(PhMeta::OptionsMethod, "sceneOptions")
      .meta(PhMeta::Description,
            "The scene, by the id of its asset. It plays with the state, "
            "whether it is among the state's own scenes or not.")
      .property("pins", &PhFlowSceneNode::pins, &PhFlowSceneNode::setPins)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What the pins stand for. The node sees to them itself; `sync` is "
            "what there is to choose.")
      .method("sceneOptions", &PhFlowSceneNode::sceneOptions)
      .meta(PhMeta::ReadOnly)
      .method("setSync", &PhFlowSceneNode::setSync)
      .params({"input", "sync"})
      .meta(PhMeta::Description,
            "Whether the scene waits for the one that is wired to this input.");

  PhType<PhFlowProgramNode>("FlowProgramNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhSceneFlowNode>()
      .typeMeta(PhMeta::Category, "States")
      .typeMeta(PhMeta::GraphFamily, PhSceneFlow::kInsideFamily)
      .typeMeta(PhMeta::Label, "Program")
      .typeMeta(PhMeta::Description,
                "Inside a Scene State: what is wired to it is what a Program "
                "layer shows of the state, whatever the state's `picture` "
                "says.");
}
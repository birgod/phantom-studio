#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhScenePins.hpp"
#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// What a pin of a Scene node stands for in the scene. The pin is known by its
// name, so that a copy of the node has it too.
struct PH_API PhFlowScenePin {
  PhScenePinKind kind = PhScenePinKind::Canvas;
  std::string name;
  std::string objectId;                         // PhScenePin::objectId
  PhSceneWireSync sync = PhSceneWireSync::Auto; // of an input's wire

  bool operator==(const PhFlowScenePin &) const = default;
};

/**
 * @brief A scene, inside a Scene State or an Always On
 *
 * Its outputs are the scene's canvases and cameras, its inputs the Scene Inputs
 * in it. A wire from one to another has that scene draw with this one's picture
 * while the state is on, whatever either of them says of itself.
 *
 * ⚠️ The pins are the scene's: they come, go and are renamed with what they
 * stand for (follow). One that is wired stays when that is gone, and says so,
 * until it is unwired: what was wired by hand is not thrown away for a scene
 * that is being worked on.
 */
class PH_API PhFlowSceneNode : public PhSceneFlowNode {
public:
  static constexpr const char *kPicture = "picture"; // the type of its pins

  PhFlowSceneNode();
  void process() override {}

  // By its asset's id.
  const std::string &sceneAsset() const { return _scene; }
  void setSceneAsset(const std::string &scene);
  std::string sceneOptions() const;

  const std::vector<PhFlowScenePin> &pins() const { return _pins; }
  void setPins(const std::vector<PhFlowScenePin> &pins);
  // Of one of its ports; null for none.
  const PhFlowScenePin *pinOf(const PhGraphPort &port) const;
  PhSceneWireSync syncOf(const std::string &input) const;
  void setSync(const std::string &input, PhSceneWireSync sync);

  // Has the pins the scene has now.
  void follow(const std::vector<PhScenePin> &now);
  // The names of those that are wired, and not in the scene, by that.
  const std::vector<std::string> &absentPins() const { return _absent; }

private:
  std::string _scene;
  std::vector<PhFlowScenePin> _pins;
  std::vector<std::string> _absent;
  // The ports of pins that are gone. Once the edit that took one away is
  // undone it has the same port again, which is what an undone wire asks for.
  std::map<std::pair<bool, std::string>, std::shared_ptr<PhGraphPort>> _former;

  PhGraphPort *portOf(const PhFlowScenePin &pin) const;
  bool isWired(const PhGraphPort &port) const;
};

// Inside a Scene State, where its picture is wired to: what a Program layer
// shows of the state.
class PH_API PhFlowProgramNode : public PhSceneFlowNode {
public:
  PhFlowProgramNode();
  void process() override {}
};
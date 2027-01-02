#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneDirector.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// The nodes a Scene Flow (PhSceneFlow) is made of beside those of any graph.
// They say what the flow is; the flow reads them, and has them fire. In any
// other graph they would do nothing, so no other offers them.
class PH_API PhSceneFlowNode : public PhGraphNode {
public:
  explicit PhSceneFlowNode(const std::string &name);

  // What is wrong with it, or how it is doing. The flow works it out.
  PhDiagnostic status() const { return _status; }
  void setStatus(PhDiagnostic status);

  // Whether it was fired since this was asked last: a pulse on its exec input,
  // or its button.
  bool takeAsked() { return std::exchange(_asked, false); }
  void process() override { _asked = true; }

protected:
  void onStart() override;

private:
  PhDiagnostic _status = PhDiagnostic::info("");
  bool _asked = false;
};

// Where the flow begins. `failed` is for a state to take refuge in: it fires
// whenever a state could not be entered, or a scene that is on no longer
// answers, and the state itself has nothing wired to its own `failed`.
class PH_API PhSceneFlowStartNode : public PhSceneFlowNode {
public:
  PhSceneFlowStartNode();
  void process() override {}
};

// A state: the scenes that play while it is on. A pulse into `enter` has it on
// next, whichever is on now.
class PH_API PhSceneStateNode : public PhSceneFlowNode {
public:
  PhSceneStateNode();

  const std::vector<std::string> &scenes() const { return _scenes; }
  void setScenes(const std::vector<std::string> &scenes);
  std::string sceneOptions() const;
  PhSceneLeave onLeave() const { return _onLeave; }
  void setOnLeave(PhSceneLeave onLeave);
  bool isActive() const { return _isActive; }

  // Of the flow: how it is doing, on its pins.
  void show(bool isActive, double seconds, const std::string &error);

protected:
  void onStart() override;

private:
  std::vector<std::string> _scenes;
  PhSceneLeave _onLeave = PhSceneLeave::Stop;
  bool _isActive = false;
};

// What leads from one state to another (PhSceneTransitionNode).
enum class PhSceneTransitionWhen {
  Fired,    // a pulse into `go`
  Finished, // what the state's first scene plays came to its end
  After,    // the state has been on for so long
};

// A way from a state to another that is open only while the first is on:
// wired to its `onward`, or to several states'. With none wired, from any.
// A pulse into `go` always takes it.
class PH_API PhSceneTransitionNode : public PhSceneFlowNode {
public:
  PhSceneTransitionNode();

  PhSceneTransitionWhen when() const { return _when; }
  void setWhen(PhSceneTransitionWhen when);
  double seconds() const { return _seconds; }
  void setSeconds(double seconds);
  bool isTimed() const { return _when == PhSceneTransitionWhen::After; }

  // ⚠️ `from` says where it leads from and takes nothing: a pulse there, as one
  // wired to a state's `entered` gets, does not count.
  void process() override;

private:
  uint64_t _seenFrom = 0;
  PhSceneTransitionWhen _when = PhSceneTransitionWhen::Fired;
  double _seconds = 10.0;
};

// Scenes that play with every state: what measures, what is heard all along,
// what several states draw with. They begin with the first state.
class PH_API PhAlwaysOnNode : public PhSceneFlowNode {
public:
  PhAlwaysOnNode();
  void process() override {}

  const std::vector<std::string> &scenes() const { return _scenes; }
  void setScenes(const std::vector<std::string> &scenes);
  std::string sceneOptions() const;

private:
  std::vector<std::string> _scenes;
};

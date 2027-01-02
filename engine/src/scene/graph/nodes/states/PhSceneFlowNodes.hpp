#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneDirector.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class PhTextureResource;

// The nodes a Scene Flow (PhSceneFlow) is made of beside those of any graph.
// They say what the flow is; the flow reads them, and has them fire. In any
// other graph they would do nothing, so no other offers them.
//
// What they have in common, whether they have something in them or not.
class PH_API PhSceneFlowPart {
public:
  virtual ~PhSceneFlowPart() = default;

  // What is wrong with it, or how it is doing. The flow works it out.
  PhDiagnostic status() const { return _status; }
  void setStatus(PhDiagnostic status);

  // Whether it was fired since this was asked last: a pulse on its exec input,
  // or its button.
  bool isAsked() const { return _asked; }
  bool takeAsked() { return std::exchange(_asked, false); }

protected:
  virtual void statusChanged() = 0;
  void ask(bool isAsked = true) { _asked = isAsked; }

private:
  PhDiagnostic _status = PhDiagnostic::info("");
  bool _asked = false;
};

class PH_API PhSceneFlowNode : public PhGraphNode, public PhSceneFlowPart {
public:
  explicit PhSceneFlowNode(const std::string &name);
  void process() override { ask(); }

protected:
  void onStart() override;
  void statusChanged() override { notifyPropertyChanged("status"); }
};

// Scenes that play together. In it is what they draw with of each other's: a
// Scene node (PhFlowSceneNode) for each of them that gives or takes a picture,
// and the wires between them. None of that is run; the flow reads it.
class PH_API PhSceneSetNode : public PhContainerNode, public PhSceneFlowPart {
public:
  explicit PhSceneSetNode(const std::string &name);
  void process() override { ask(); }

  const std::vector<std::string> &scenes() const { return _scenes; }
  void setScenes(const std::vector<std::string> &scenes);
  std::string sceneOptions() const;
  // The asset of the flow it is in, which cannot be one of them.
  void setOwnFlow(const std::string &asset) { _ownFlow = asset; }
  // Those, and then the ones only a Scene node in it names.
  std::vector<std::string> allScenes() const;

  // ⚠️ What is in it has no steps: nothing of it goes into the graph around.
  bool runsApart() const override { return true; }
  std::string contentsFamily() const override;

protected:
  void onStart() override;
  void statusChanged() override { notifyPropertyChanged("status"); }
  // Nothing in it is run.
  bool playsDriven() const override { return false; }

private:
  std::string _ownFlow;
  std::vector<std::string> _scenes;
};

// Where the flow begins. `failed` is for a state to take refuge in: it fires
// whenever a state could not be entered, or a scene that is on no longer
// answers, and the state itself has nothing wired to its own `failed`.
class PH_API PhSceneFlowStartNode : public PhSceneFlowNode {
public:
  PhSceneFlowStartNode();
  void process() override {}

  PhSceneResume resume() const { return _resume; }
  void setResume(PhSceneResume resume);
  bool log() const { return _isLogged; }
  void setLog(bool isLogged);

private:
  PhSceneResume _resume = PhSceneResume::Never;
  bool _isLogged = false;
};

// A state: the scenes that play while it is on. A pulse into `enter` has it on
// next, whichever is on now; one into `prepare` has it ready, and waiting for
// that.
class PH_API PhSceneStateNode : public PhSceneSetNode {
public:
  PhSceneStateNode();
  void process() override;

  // As takeAsked, of `prepare`.
  bool takePrepareAsked() { return std::exchange(_isPrepareAsked, false); }

  PhSceneLeave onLeave() const { return _onLeave; }
  void setOnLeave(PhSceneLeave onLeave);
  const std::string &picture() const { return _picture; }
  void setPicture(const std::string &picture);
  std::string pictureOptions() const;
  bool isActive() const { return _isActive; }

  // Of the flow: how it is doing, on its pins.
  void show(bool isActive, double seconds, const std::string &error);

protected:
  void onStart() override;

private:
  PhSceneLeave _onLeave = PhSceneLeave::Stop;
  std::string _picture;
  uint64_t _seenEnter = 0;
  uint64_t _seenPrepare = 0;
  bool _isPrepareAsked = false;
  bool _isActive = false;
};

// Has the state on that was made ready, or lets go of it, whichever that is:
// for whoever runs the show by hand.
class PH_API PhSceneTakeNode : public PhSceneFlowNode {
public:
  PhSceneTakeNode();
  // ⚠️ `letGo` counts only where `take` was not fired with it.
  void process() override;

  bool takeLetGoAsked() { return std::exchange(_isLetGoAsked, false); }

protected:
  void onStart() override;

private:
  uint64_t _seenTake = 0;
  uint64_t _seenLetGo = 0;
  bool _isLetGoAsked = false;
};

// What leads from one state to another (PhSceneTransitionNode).
enum class PhSceneTransitionWhen {
  Fired,    // a pulse into `go`
  Finished, // what the state's first scene plays came to its end
  After,    // the state has been on for so long
};

// A way from a state to another that is open only while the first is on:
// wired to its `onward`, or to several states'. With none wired, from any.
// A pulse into `go` always takes it. How the one state gives way to the other,
// to the eye and the ear, is its to say as well.
class PH_API PhSceneTransitionNode : public PhSceneFlowNode {
public:
  PhSceneTransitionNode();
  ~PhSceneTransitionNode() override;

  PhSceneTransitionWhen when() const { return _when; }
  void setWhen(PhSceneTransitionWhen when);
  double seconds() const { return _seconds; }
  void setSeconds(double seconds);
  bool isTimed() const { return _when == PhSceneTransitionWhen::After; }

  PhTransition transition() const { return _change.look.kind; }
  void setTransition(PhTransition transition);
  double duration() const { return _change.duration; }
  void setDuration(double seconds);
  PhTweenEasing easing() const { return _change.easing; }
  void setEasing(PhTweenEasing easing);
  float angle() const { return _change.look.angle; }
  void setAngle(float degrees);
  float softness() const { return _change.look.softness; }
  void setSoftness(float softness);
  bool reverse() const { return _change.look.reverse; }
  void setReverse(bool reverse);
  float grain() const { return _change.look.grain; }
  void setGrain(float pixels);
  int tiles() const { return _change.look.tiles; }
  void setTiles(int down);
  PhColor color() const { return _change.look.color; }
  void setColor(const PhColor &color);
  PhRef<PhTextureResource> pattern() const;
  void setPattern(PhRef<PhTextureResource> pattern);
  // Whether the sound takes as long as the picture, or `soundDuration`.
  bool soundFollows() const { return _soundFollows; }
  void setSoundFollows(bool follows);
  double soundDuration() const { return _soundDuration; }
  void setSoundDuration(double seconds);

  bool isMixed() const { return transition() != PhTransition::Cut; }
  bool hasAngle() const;
  bool hasEdge() const;
  bool hasReverse() const;
  bool hasOwnSound() const { return !_soundFollows; }

  // All of the above.
  PhSceneChange change() const;

  // ⚠️ `from` says where it leads from and takes nothing: a pulse there, as one
  // wired to a state's `entered` gets, does not count.
  void process() override;

private:
  uint64_t _seenFrom = 0;
  PhSceneTransitionWhen _when = PhSceneTransitionWhen::Fired;
  double _seconds = 10.0;
  PhSceneChange _change; // but for its pattern and its sound
  PhRef<PhTextureResource> _pattern;
  bool _soundFollows = true;
  double _soundDuration = 1.0;

  template <typename T> void set(T &value, const T &to, const char *name);
};

// Scenes that play with every state: what measures, what is heard all along,
// what several states draw with. They begin with the first state.
class PH_API PhAlwaysOnNode : public PhSceneSetNode {
public:
  PhAlwaysOnNode();
  void process() override {}
};

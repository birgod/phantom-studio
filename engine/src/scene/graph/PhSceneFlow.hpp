#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>
#include <string>

/**
 * @brief The show as a graph: which scenes play when, and what leads on
 *
 * A graph that plays as any Graph Scene does, with states (PhSceneStateNode)
 * and ways between them (PhSceneTransitionNode) beside all the nodes there are:
 * what has a show go on -- a marker, a message, a schedule, a visitor -- is
 * whatever a graph can hear.
 *
 * It says which state is to be next; PhSceneDirector has the scenes open, play
 * and go accordingly, and this tells the nodes what became of it.
 *
 * Opened at launch (PhLaunchSettings) it plays, however it was saved.
 */
class PH_API PhSceneFlow : public PhGraphScene {
public:
  // Of the nodes that are for it alone (PhGraph::extraFamily).
  static constexpr const char *kFamily = "sceneFlow";

  // A start, and a first state for it to lead to.
  PhSceneFlow();
  ~PhSceneFlow() override;

  // What the graph says, as the director takes it. Looks at every node as well
  // and has it say what is wrong with it. On the scene's thread.
  PhSceneFlowPlan read();
  // The first thing that is wrong with it, or how it is doing.
  PhDiagnostic status() const;
  // The name of the state that is on; empty for none.
  std::string currentState() const;
  // Has the state of this name, or with this id, on next. False when there is
  // none, or the flow does not play.
  bool goTo(const std::string &state);

  void previewExpressions() override;

protected:
  PhTypeInfo *ownType() const override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  // Whether the director plays it.
  bool hasBegun() const;
};

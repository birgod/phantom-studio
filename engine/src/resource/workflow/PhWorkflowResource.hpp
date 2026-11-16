#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <cstdint>
#include <string>
#include <vector>

enum class PhWorkflowState : uint8_t { NotReady, Ready, Done };

// A step that can start once `ready`, and is finished once `done`.
inline PhWorkflowState phWorkflowState(bool ready, bool done) {
  return !ready ? PhWorkflowState::NotReady
         : done ? PhWorkflowState::Done
                : PhWorkflowState::Ready;
}

// One step of a workflow, as the workflow says it is now.
struct PH_API PhWorkflowStep {
  std::string name; // what PhMeta::WorkflowStep names on its rows and actions
  std::string title;
  std::string help;
  PhWorkflowState state = PhWorkflowState::NotReady;
  // What the step's commands apply to, a reflected type name, and the commands:
  // each is made from {workflow, target} and is undone like any edit.
  std::string targetType;
  std::vector<std::string> commands;
};

// A tool's session, as an asset: calibrating a lens, scanning a projection.
// It is worked through in steps and keeps what it has gathered (views, scans),
// so it can be solved again without doing it again; what it makes is ordinary
// data (a Lens, a camera's position) put where it belongs by its commands.
//
// The direction is the point: nothing in a scene refers to a workflow. A step
// names the commands that apply its result and the type of object they apply
// to; whoever runs one (the editor, an agent) says which object. A resource
// cannot reach into a scene itself, and that is why the commands do.
//
// It is a sensor source because a tool shows what it sees (an "Annotated"
// picture), which a Media Player can show bigger.
class PH_API PhWorkflowResource : public PhSensorSourceResource {
public:
  // The steps in order, with their state now. Any thread.
  virtual std::vector<PhWorkflowStep> getSteps() const { return {}; }

  // The scene object the result was last applied to, by id (saved). Which
  // camera a lens is: the tools that relate a camera to something else find it
  // by this, and the editor offers it first the next time. A command sets it.
  std::string getAppliedTo() const;
  void setAppliedTo(const std::string &objectId);

private:
  std::string _appliedTo;
};

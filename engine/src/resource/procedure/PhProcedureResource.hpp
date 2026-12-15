#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <cstdint>
#include <string>
#include <vector>

enum class PhProcedureState : uint8_t { NotReady, Ready, Done };

// A step that can start once `ready`, and is finished once `done`.
inline PhProcedureState phProcedureState(bool ready, bool done) {
  return !ready ? PhProcedureState::NotReady
         : done ? PhProcedureState::Done
                : PhProcedureState::Ready;
}

// One step of a procedure, as the procedure says it is now.
struct PH_API PhProcedureStep {
  std::string name; // what PhMeta::ProcedureStep names on its rows and actions
  std::string title;
  std::string help;
  PhProcedureState state = PhProcedureState::NotReady;
  // What the step's commands apply to, a reflected type name, and the commands:
  // each is made from {procedure, target} and is undone like any edit.
  std::string targetType;
  std::vector<std::string> commands;
};

// A tool's session, as an asset: calibrating a lens, scanning a projection.
// It is worked through in steps and keeps what it has gathered (views, scans),
// so it can be solved again without doing it again; what it makes is ordinary
// data (a Lens, a camera's position) put where it belongs by its commands.
//
// The direction is the point: nothing in a scene refers to a procedure. A step
// names the commands that apply its result and the type of object they apply
// to; whoever runs one (the editor, an agent) says which object. A resource
// cannot reach into a scene itself, and that is why the commands do.
//
// It is a sensor source because a tool shows what it sees (an "Annotated"
// picture), which a Media Player can show bigger.
class PH_API PhProcedureResource : public PhSensorSourceResource {
public:
  // The steps in order, with their state now. Any thread.
  virtual std::vector<PhProcedureStep> getSteps() const { return {}; }

  // The scene object the result was last applied to, by id (saved). Which
  // camera a lens is: the tools that relate a camera to something else find it
  // by this, and the editor offers it first the next time. A command sets it.
  std::string getAppliedTo() const;
  void setAppliedTo(const std::string &objectId);

private:
  std::string _appliedTo;
};

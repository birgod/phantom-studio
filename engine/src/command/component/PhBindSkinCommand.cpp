#include "command/component/PhBindSkinCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"

PhBindSkinCommand::PhBindSkinCommand(PhObject *component)
    : _skin(dynamic_cast<PhSkinComponent3d *>(component)) {}

PhBindSkinCommand::Bound PhBindSkinCommand::of(const PhSkinComponent3d &skin) {
  return {skin.boundJoints(), skin.boundAt()};
}

void PhBindSkinCommand::put(PhSkinComponent3d &skin, const Bound &bound) {
  skin.setBoundJoints(bound.joints);
  skin.setBoundAt(bound.at);
}

std::string PhBindSkinCommand::whyNot() const {
  const PhSkinComponent3d *skin = _skin.get();
  return !skin     ? "It is no Skin."
         : _isDone ? std::string()
                   : skin->whyNotBind();
}

void PhBindSkinCommand::execute() {
  PhSkinComponent3d *skin = _skin.get();
  if (!skin)
    return;
  // Done again, it is as it was then, wherever the bones are now.
  if (_isDone)
    return put(*skin, _after);
  _before = of(*skin);
  if (!skin->bind())
    return;
  _after = of(*skin);
  _isDone = true;
}

void PhBindSkinCommand::undo() {
  if (PhSkinComponent3d *skin = _skin.get(); skin && _isDone)
    put(*skin, _before);
}

std::string PhUnbindSkinCommand::whyNot() const {
  const PhSkinComponent3d *skin = _skin.get();
  return !skin                        ? "It is no Skin."
         : _isDone || skin->isBound() ? std::string()
                                      : "It is not bound here.";
}

void PhUnbindSkinCommand::execute() {
  PhSkinComponent3d *skin = _skin.get();
  if (!skin)
    return;
  if (!_isDone)
    _before = of(*skin);
  _isDone = true;
  skin->unbind();
}

PH_REGISTRATION {
  PhType<PhBindSkinCommand>("BindSkinCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .typeMeta(PhMeta::Label, "Bind to Skeleton")
      .constructor<PhObject *>()
      .params({"component"});
  PhType<PhUnbindSkinCommand>("UnbindSkinCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .typeMeta(PhMeta::Label, "Unbind from Skeleton")
      .constructor<PhObject *>()
      .params({"component"});
}

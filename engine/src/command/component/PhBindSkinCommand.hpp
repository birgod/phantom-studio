#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

class PhObject;
class PhSkinComponent3d;

// Binds the mesh of a Skin to the bones under its skeleton
// (PhSkinComponent3d::bind), as one undoable step.
class PH_API PhBindSkinCommand : public PhCommand {
public:
  explicit PhBindSkinCommand(PhObject *component);

  void execute() override;
  void undo() override;
  std::string name() const override { return "Bind to Skeleton"; }
  std::string whyNot() const override;

protected:
  struct Bound {
    std::vector<std::string> joints;
    std::vector<float> at;
  };
  static Bound of(const PhSkinComponent3d &skin);
  static void put(PhSkinComponent3d &skin, const Bound &bound);

  PhRef<PhSkinComponent3d> _skin;
  Bound _before, _after;
  bool _isDone = false;
};

// Back to the skin that the model came with.
class PH_API PhUnbindSkinCommand : public PhBindSkinCommand {
public:
  using PhBindSkinCommand::PhBindSkinCommand;

  void execute() override;
  std::string name() const override { return "Unbind from Skeleton"; }
  std::string whyNot() const override;
};

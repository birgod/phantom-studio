#pragma once

#include "PhApi.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <string_view>

class PhCommand;

class PH_API PhCommandServer : public PhSubsystem {
public:
  PhCommandServer();
  ~PhCommandServer() override;

  bool initialize() override;
  void finalize() override;

  void execute(std::unique_ptr<PhCommand> cmd);
  void undo();
  void redo();
  bool canUndo() const;
  bool canRedo() const;

  // Group multiple commands into a single undo step
  void beginGroup(std::string_view name);
  void endGroup();

  void clear();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

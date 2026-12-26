#pragma once

#include "command/PhCommand.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhCommandGroup : public PhCommand {
  std::string _name;
  std::vector<std::unique_ptr<PhCommand>> _commands;

public:
  explicit PhCommandGroup(std::string name) : _name(std::move(name)) {}

  void add(std::unique_ptr<PhCommand> cmd) {
    if (cmd)
      _commands.push_back(std::move(cmd));
  }

  bool isEmpty() const { return _commands.empty(); }

  // Every command in it, a nested group's included.
  void forEachCommand(const std::function<void(PhCommand &)> &visit) {
    for (auto &cmd : _commands) {
      if (auto *group = dynamic_cast<PhCommandGroup *>(cmd.get()))
        group->forEachCommand(visit);
      else
        visit(*cmd);
    }
  }

  void execute() override {
    for (auto &cmd : _commands)
      cmd->execute();
  }

  void undo() override {
    for (auto it = _commands.rbegin(); it != _commands.rend(); ++it)
      (*it)->undo();
  }

  std::string name() const override { return _name; }

  void forEachEdit(const EditVisitor &visit) const override {
    for (const auto &cmd : _commands)
      cmd->forEachEdit(visit);
  }
};

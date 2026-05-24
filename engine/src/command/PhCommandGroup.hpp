#pragma once

#include "PhCommand.hpp"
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

  void execute() override {
    for (auto &cmd : _commands)
      cmd->execute();
  }

  void undo() override {
    for (auto it = _commands.rbegin(); it != _commands.rend(); ++it)
      (*it)->undo();
  }

  std::string getName() const override { return _name; }
};

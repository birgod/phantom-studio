#pragma once

#include "command/PhCommand.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>

#include <nlohmann/json.hpp>

class PhTypeInfo;

// A command run by its reflected name, as an agent (command_execute) or a menu
// (PhMeta::ComponentCommands) names one, ready for PhCommandServer::execute.

// The command reflection created: the instance is kept alive for as long as
// the history holds the step. Null when it is not a command.
PH_API std::unique_ptr<PhCommand> phAdoptCommand(const PhTypeInfo &type,
                                                 const PhVariant &instance);

// Constructs a command of `typeName` from its arguments as command_execute
// takes them ({ args?: [], kwargs?: {} }, objects by id), each converted to the
// type the constructor declares. Null when there is no such command or no
// constructor takes the arguments; why, then, in `diagnostic`.
PH_API std::unique_ptr<PhCommand>
phCreateCommand(const std::string &typeName, const nlohmann::json &params,
                std::string *diagnostic = nullptr);

// Makes the command and executes it through the command server (undoable), on
// the thread of the scene that owns an object its arguments name (by id, or
// {"$ref": id}), and waits; here when it names no scene object (settings,
// assets). The one way a command is run by name: command_execute and the
// editor's workflow steps both come here. False with why in `diagnostic`.
PH_API bool phExecuteCommand(const std::string &typeName,
                             const nlohmann::json &params,
                             std::string *diagnostic = nullptr);

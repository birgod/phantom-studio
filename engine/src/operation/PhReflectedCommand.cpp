#include "PhReflectedCommand.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhReflection.hpp"
#include "PhReflectionRpc.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

namespace {

// The command inside a reflected instance: the registered base-class cast is
// what turns the concrete type back into the one the history understands.
PhCommand *commandOf(const PhTypeInfo &type, void *instance) {
  if (!instance)
    return nullptr;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("Command");
  for (size_t i = 0; i < type.getBaseClassCount(); ++i) {
    const PhBaseClassInfo *info = type.getBaseClassAt(i);
    if (info && info->getType() == base)
      return static_cast<PhCommand *>(info->cast(instance));
  }
  return nullptr;
}

// Keeps the reflected instance alive for as long as the history holds the step.
class PhSharedCommand : public PhCommand {
public:
  explicit PhSharedCommand(std::shared_ptr<PhCommand> command)
      : _command(std::move(command)) {}
  void execute() override { _command->execute(); }
  void undo() override { _command->undo(); }
  std::string getName() const override { return _command->getName(); }

private:
  std::shared_ptr<PhCommand> _command;
};

} // namespace

std::unique_ptr<PhCommand> phAdoptCommand(const PhTypeInfo &type,
                                          const PhVariant &instance) {
  std::shared_ptr<void> object = instance.getObjectRef();
  PhCommand *command = commandOf(type, object.get());
  if (!command)
    return nullptr;
  return std::make_unique<PhSharedCommand>(
      std::shared_ptr<PhCommand>(std::move(object), command));
}

std::unique_ptr<PhCommand> phCreateCommand(const std::string &typeName,
                                           const nlohmann::json &params,
                                           std::string *diagnostic) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("Command");
  if (!type || !base || !PhTypeRegistry::isDerivedFrom(type, base)) {
    if (diagnostic)
      *diagnostic = typeName + " is not an editing command";
    return nullptr;
  }
  PhVariant created;
  try {
    created = PhReflectionRpc::createInstance(*type, params);
  } catch (const PhJsonRpcPeer::Error &error) {
    if (diagnostic)
      *diagnostic = error.message;
    return nullptr;
  }
  auto command = phAdoptCommand(*type, created);
  if (!command && diagnostic)
    *diagnostic = "could not create " + typeName;
  return command;
}

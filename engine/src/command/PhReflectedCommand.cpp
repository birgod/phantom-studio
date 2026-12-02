#include "command/PhReflectedCommand.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhReflectionRpc.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

namespace {

// The command inside a reflected instance: the registered base-class casts turn
// the concrete type back into the one the history understands, however many
// bases it goes through.
PhCommand *commandOf(const PhTypeInfo &type, void *instance) {
  if (!instance)
    return nullptr;
  return static_cast<PhCommand *>(
      PhTypeChain::upcast(const_cast<PhTypeInfo *>(&type),
                          PhTypeRegistry::getTypeByName("Command"), instance));
}

// Keeps the reflected instance alive for as long as the history holds the step.
class PhSharedCommand : public PhCommand {
public:
  explicit PhSharedCommand(std::shared_ptr<PhCommand> command)
      : _command(std::move(command)) {}
  void execute() override { _command->execute(); }
  void undo() override { _command->undo(); }
  std::string getName() const override { return _command->getName(); }
  // ⚠️ Every hook goes through: one left out answers with the default, and a
  // refused command reports success.
  std::string whyNot() const override { return _command->whyNot(); }
  bool canMerge(const PhCommand *other) const override {
    auto *o = dynamic_cast<const PhSharedCommand *>(other);
    return o && _command->canMerge(o->_command.get());
  }
  void mergeWith(PhCommand *other) override {
    if (auto *o = dynamic_cast<PhSharedCommand *>(other))
      _command->mergeWith(o->_command.get());
  }

private:
  std::shared_ptr<PhCommand> _command;
};

// Every id the arguments could be naming: { "$ref": id } and plain strings.
std::vector<std::string> referencedIds(const nlohmann::json &args) {
  std::vector<std::string> ids;
  const auto walk = [&ids](const auto &self,
                           const nlohmann::json &value) -> void {
    if (value.is_object()) {
      if (auto it = value.find("$ref"); it != value.end() && it->is_string())
        ids.push_back(it->get<std::string>());
      for (const auto &[key, item] : value.items())
        self(self, item);
    } else if (value.is_array()) {
      for (const auto &item : value)
        self(self, item);
    } else if (value.is_string()) {
      ids.push_back(value.get<std::string>());
    }
  };
  walk(walk, args);
  return ids;
}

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

bool phExecuteCommand(const std::string &typeName, const nlohmann::json &params,
                      std::string *diagnostic) {
  // The command names what it acts on, so its arguments say which scene's
  // thread it has to run on.
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhSceneServer>())
    for (const std::string &id : referencedIds(params))
      if ((runtime = server->findRuntimeForObject(id)))
        break;

  auto *commands = PhEngine::getInstance().findSubsystem<PhCommandServer>();
  std::string why;
  bool done = false;
  auto run = [&] {
    auto command = phCreateCommand(typeName, params, &why);
    if (!command)
      return;
    if ((why = command->whyNot()); !why.empty())
      return;
    if (commands)
      commands->execute(std::move(command));
    else
      command->execute();
    done = true;
  };
  if (runtime)
    runtime->runTaskSync([&](PhScene &) { run(); });
  else
    run();
  if (!done && diagnostic)
    *diagnostic = why;
  return done;
}

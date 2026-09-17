#include "PhToolCatalog.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhCommand.hpp"
#include "PhCommandServer.hpp"
#include "PhEngine.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflectionRpc.hpp"
#include "PhScene.hpp"
#include "PhSceneObject.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <unordered_map>

struct PhToolCatalog::Impl {
  std::unordered_map<std::string, Tool> tools;
};

PhToolCatalog::PhToolCatalog() : _impl(std::make_unique<Impl>()) {}

PhToolCatalog::~PhToolCatalog() = default;

void PhToolCatalog::add(Tool tool) {
  if (tool.name.empty() || !tool.handler)
    return;
  _impl->tools[tool.name] = std::move(tool);
}

bool PhToolCatalog::remove(const std::string &name) {
  return _impl->tools.erase(name) > 0;
}

bool PhToolCatalog::has(const std::string &name) const {
  return _impl->tools.contains(name);
}

const PhToolCatalog::Tool *PhToolCatalog::find(const std::string &name) const {
  auto it = _impl->tools.find(name);
  return it == _impl->tools.end() ? nullptr : &it->second;
}

std::vector<std::string> PhToolCatalog::names() const {
  std::vector<std::string> result;
  result.reserve(_impl->tools.size());
  for (const auto &[name, tool] : _impl->tools)
    result.push_back(name);
  return result;
}

size_t PhToolCatalog::size() const { return _impl->tools.size(); }

bool PhToolCatalog::isReadOnly(const std::string &name) const {
  const Tool *tool = find(name);
  return tool && tool->readOnly;
}

bool PhToolCatalog::isReadOnly(const std::string &name,
                               const Json &args) const {
  const Tool *tool = find(name);
  if (!tool)
    return false;
  if (tool->readOnly)
    return true;
  try {
    return tool->readOnlyWhen && tool->readOnlyWhen(args);
  } catch (const std::exception &) {
    return false; // what cannot be told is asked about
  }
}

PhToolCatalog::Json PhToolCatalog::listJson() const {
  Json list = Json::array();
  for (const auto &[name, tool] : _impl->tools) {
    list.push_back(
        {{"name", tool.name},
         {"description", tool.description},
         {"inputSchema", tool.inputSchema.is_null() ? Json{{"type", "object"}}
                                                    : tool.inputSchema},
         {"annotations", {{"readOnlyHint", tool.readOnly}}}});
  }
  return list;
}

PhToolCatalog::Json PhToolCatalog::call(const std::string &name,
                                        const Json &args) const {
  const Tool *tool = find(name);
  if (!tool)
    throw std::out_of_range("unknown tool: " + name);
  return tool->handler(args.is_null() ? Json::object() : args);
}

namespace {

// Run a reflection helper, converting its JSON-RPC error into a plain
// std::runtime_error so the catalog reports a uniform tool failure.
template <typename Fn> auto reflect(Fn &&fn) -> decltype(fn()) {
  try {
    return fn();
  } catch (const PhJsonRpcPeer::Error &e) {
    throw std::runtime_error(e.message);
  }
}

PhToolCatalog::Json objectSchema(std::vector<const char *> required) {
  using Json = PhToolCatalog::Json;
  Json props = Json::object();
  for (const char *name : required)
    props[name] = {{"type", "string"}};
  Json req = Json::array();
  for (const char *name : required)
    req.push_back(name);
  return Json{{"type", "object"}, {"properties", props}, {"required", req}};
}

// What the object_* tools act on: { object: <id> } or { subsystem: <name> },
// plus the named required fields.
PhToolCatalog::Json targetSchema(std::vector<const char *> required) {
  using Json = PhToolCatalog::Json;
  Json schema = objectSchema(std::move(required));
  schema["properties"]["object"] = {{"type", "string"}};
  schema["properties"]["subsystem"] = {{"type", "string"}};
  return schema;
}

// Every id an argument names, so the runtime that owns them can be found.
std::vector<std::string> referencedIds(const PhToolCatalog::Json &args) {
  std::vector<std::string> ids;
  const auto walk = [&ids](const auto &self,
                           const PhToolCatalog::Json &value) -> void {
    if (value.is_object()) {
      if (auto it = value.find("$ref"); it != value.end() && it->is_string())
        ids.push_back(it->get<std::string>());
      for (const auto &[key, item] : value.items())
        self(self, item);
    } else if (value.is_array()) {
      for (const auto &item : value)
        self(self, item);
    } else if (value.is_string()) {
      // Plain ids are accepted as well as { "$ref": ... }.
      ids.push_back(value.get<std::string>());
    }
  };
  walk(walk, args);
  return ids;
}

// The command inside a reflected instance: the registered base-class cast is
// what turns the concrete type back into the one the history understands.
PhCommand *commandOf(PhTypeInfo &type, void *instance) {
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

PhSceneServer *sceneServer() {
  return PhEngine::getInstance().getSubsystem<PhSceneServer>();
}

// What a model can take in whole, on its longest side.
constexpr int kLongestImageSide = 1568;

// Run a reflection helper with the images it meets sent as MCP image blocks
// beside the JSON text, which marks each place one stood with { "$image": {
// attached: <n> } }. Runs on the calling thread: the sink is thread-local.
PhToolCatalog::Json withImages(const std::function<PhToolCatalog::Json()> &fn) {
  using Json = PhToolCatalog::Json;
  Json images = Json::array();
  Json result;
  {
    PhReflectionRpc::ScopedImageSink sink([&images](const PhImage &image) {
      Json encoded = PhReflectionRpc::encodeImage(image, kLongestImageSide);
      images.push_back({{"type", "image"},
                        {"data", std::move(encoded["data"])},
                        {"mimeType", encoded["mimeType"]}});
      return Json{{"$image",
                   {{"attached", images.size()},
                    {"width", encoded["width"]},
                    {"height", encoded["height"]}}}};
    });
    result = reflect(fn);
  }
  if (images.empty())
    return result;
  Json content = Json::array({{{"type", "text"}, {"text", result.dump()}}});
  for (auto &image : images)
    content.push_back(std::move(image));
  return {{"content", std::move(content)}};
}

// Run a reflection helper on the thread that owns the params' "object": when
// the object belongs to a scene runtime, execute synchronously on that
// runtime's thread; otherwise inline. Keeps live-scene access on the owning
// thread, since editor runtimes run their scene on a dedicated loop thread.
PhToolCatalog::Json
runReflection(const PhToolCatalog::Json &params,
              PhReflectionRpc::Json (*fn)(const PhReflectionRpc::Json &)) {
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = sceneServer()) {
    const std::string objectId = params.value("object", std::string());
    if (!objectId.empty())
      runtime = server->findRuntimeForObject(objectId);
  }
  const auto run = [&] { return withImages([&] { return fn(params); }); };
  if (!runtime)
    return run();

  PhToolCatalog::Json result;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      result = run();
    } catch (...) {
      error = std::current_exception();
    }
  });
  if (error)
    std::rethrow_exception(error);
  return result;
}

// The JSON a tool was given, as the value `name` of `target` takes: enum names,
// a value type's fields over its current value, references by id.
PhVariant valueFor(PhObject &target, const std::string &name,
                   const PhToolCatalog::Json &value) {
  void *owner = &target;
  PhPropertyInfo *prop =
      target.getTypeInfo()->findProperty(name, &target, &owner);
  if (!prop)
    throw std::runtime_error("no property: " + name);
  return reflect(
      [&] { return PhReflectionRpc::fromJson(value, *prop, owner); });
}

void rethrowAsRuntimeError(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const PhJsonRpcPeer::Error &e) {
    throw std::runtime_error(e.message);
  }
}

// Set a property as one undoable step. For a scene object the edit runs on the
// owning runtime thread and is recorded in the command history via
// PhPropertyEditSession (honoring the edit-lock); otherwise it falls back to a
// direct reflection set (no undo).
PhToolCatalog::Json setProperty(const PhToolCatalog::Json &args) {
  const std::string objectId = args.value("object", std::string());
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = sceneServer(); server && !objectId.empty())
    runtime = server->findRuntimeForObject(objectId);
  if (!runtime)
    return reflect([&] { return PhReflectionRpc::setProperty(args); });

  const std::string propName = args.at("property").get<std::string>();
  auto *commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();

  bool applied = false;
  bool locked = false;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      PhObject *target = PhObjectRegistry::resolve(objectId);
      if (!target)
        return;
      if (propName != "locked")
        if (auto *so = dynamic_cast<PhSceneObject *>(target);
            so && so->isLockedInHierarchy()) {
          locked = true;
          return;
        }
      PhPropertyEditSession session;
      session.apply(commands, target, propName,
                    valueFor(*target, propName, args.at("value")));
      applied = true;
    } catch (...) {
      error = std::current_exception();
    }
  });
  if (error)
    rethrowAsRuntimeError(error);
  if (locked)
    throw std::runtime_error("object is locked: " + objectId);
  if (!applied)
    throw std::runtime_error("object not found: " + objectId);
  return true;
}

PhToolCatalog::Json setProperties(const PhToolCatalog::Json &args) {
  const std::string objectId = args.value("object", std::string());
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = sceneServer(); server && !objectId.empty())
    runtime = server->findRuntimeForObject(objectId);
  if (!runtime)
    return reflect([&] { return PhReflectionRpc::setProperties(args); });

  if (!args.contains("values") || !args["values"].is_object())
    throw std::runtime_error("'values' must be an object");

  auto *commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();

  bool applied = false;
  bool locked = false;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      PhObject *target = PhObjectRegistry::resolve(objectId);
      if (!target)
        return;
      if (auto *so = dynamic_cast<PhSceneObject *>(target);
          so && so->isLockedInHierarchy()) {
        locked = true;
        return;
      }

      if (commands)
        commands->beginGroup("Set properties");
      try {
        for (auto it = args["values"].begin(); it != args["values"].end();
             ++it) {
          PhPropertyEditSession session;
          session.apply(commands, target, it.key(),
                        valueFor(*target, it.key(), it.value()));
        }
        if (commands)
          commands->endGroup();
      } catch (...) {
        if (commands)
          commands->endGroup();
        throw;
      }
      applied = true;
    } catch (...) {
      error = std::current_exception();
    }
  });
  if (error)
    rethrowAsRuntimeError(error);
  if (locked)
    throw std::runtime_error("object is locked: " + objectId);
  if (!applied)
    throw std::runtime_error("object not found: " + objectId);
  return true;
}

} // namespace

void PhToolCatalog::installReflectionTools() {
  add({"engine_list_types",
       "List reflected engine type names. Optional params: base, "
       "constructibleOnly, includeAbstract, includeEnums.",
       [] {
         Json schema = objectSchema({});
         schema["properties"]["base"] = {{"type", "string"}};
         schema["properties"]["constructibleOnly"] = {{"type", "boolean"}};
         schema["properties"]["includeAbstract"] = {{"type", "boolean"}};
         schema["properties"]["includeEnums"] = {{"type", "boolean"}};
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::listTypes(args); });
       },
       true});

  add({"engine_list_enums", "List all reflected engine enum names.",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) {
         return reflect([] { return PhReflectionRpc::listEnums(); });
       },
       true});

  add({"engine_describe_type",
       "Describe a reflected type: its methods and properties.",
       objectSchema({"type"}),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::describe(args); });
       },
       true});

  add({"engine_describe_enum",
       "Describe a reflected enum: values, flags, and owning type.",
       objectSchema({"enum"}),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::describeEnum(args); });
       },
       true});

  add({"object_describe",
       "Describe what can be read and called on a target: { object: <id> } (a "
       "live object, or an asset, opened on demand) or { subsystem: <name> } "
       "(an "
       "engine service such as SceneServer, AssetServer, PluginServer, "
       "PhysicsServer or CommandServer; engine_list_types { base: "
       "\"Subsystem\" } lists them). Start here to find the methods that "
       "answer a question about the engine.",
       targetSchema({}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::describeObject);
       },
       true});

  add({"object_get",
       "Read a property of a target: { object: <id> } or { subsystem: <name> "
       "}. "
       "Enums read as names; a secret reads only as <set> or <unset>.",
       targetSchema({"property"}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperty);
       },
       true});

  add({"object_get_many",
       "Read several properties of a target ({ object } or { subsystem }). If "
       "properties is omitted, all reflected properties are returned.",
       [] {
         Json schema = targetSchema({});
         schema["properties"]["properties"] = {{"type", "array"},
                                               {"items", {{"type", "string"}}}};
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperties);
       },
       true});

  add({"object_set",
       "Set a property of a target ({ object } or { subsystem }); undoable for "
       "scene objects.",
       [] {
         Json schema = targetSchema({"property"});
         schema["properties"]["value"] = Json::object();
         schema["required"].push_back("value");
         return schema;
       }(),
       [](const Json &args) { return setProperty(args); }});

  add({"object_set_many",
       "Set several properties of a target ({ object } or { subsystem }); one "
       "undo step for scene objects.",
       [] {
         Json schema = targetSchema({"values"});
         schema["properties"]["values"] = {{"type", "object"}};
         return schema;
       }(),
       [](const Json &args) { return setProperties(args); }});

  // Constants and free functions belong to no type, so modules are the only
  // way an agent can reach them.
  add({"engine_list_modules",
       "List reflected module names. Modules hold constants and free functions "
       "that belong to no type, plus the types declared in them.",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) {
         return reflect([] { return PhReflectionRpc::listModules(); });
       },
       true});

  add({"engine_describe_module",
       "Describe a reflected module: its constants, free functions, member "
       "types and submodules.",
       objectSchema({"module"}),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::describeModule(args); });
       },
       true});

  add({"engine_get_constant",
       "Read a module constant. Params: { module, name }.",
       objectSchema({"module", "name"}),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::getConstant(args); });
       },
       true});

  add({"engine_call_function",
       "Call a module free function. Params: { module, function, args:[], "
       "kwargs:{} }.",
       [] {
         Json schema = objectSchema({"module", "function"});
         schema["properties"]["args"] = {{"type", "array"}};
         schema["properties"]["kwargs"] = {{"type", "object"}};
         return schema;
       }(),
       [](const Json &args) {
         return withImages([&] { return PhReflectionRpc::callFunction(args); });
       }});

  add({"object_call",
       "Call a reflected method: on { object: <id> } (a live object, or an "
       "asset, opened on demand), on { subsystem: <name> } (an engine service: "
       "e.g. SceneServer.getSceneInfos, AssetServer.allAssets, PluginServer."
       "plugins, PhysicsServer.getProviders, CommandServer.undo, "
       "ScriptingServer.runString to write and run Python, SceneServer.capture "
       "to see a scene, PreviewServer.thumbnail to see an asset), or a static "
       "method of { type }. Images in the result come back as images. Params: "
       "{ object|subsystem|type, method, args:[], "
       "kwargs:{} }. object_describe shows what a target offers.",
       [] {
         Json schema = targetSchema({"method"});
         schema["properties"]["type"] = {{"type", "string"}};
         schema["properties"]["args"] = {{"type", "array"}};
         schema["properties"]["kwargs"] = {{"type", "object"}};
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::callMethod);
       },
       false,
       [](const Json &args) { return PhReflectionRpc::isReadOnlyCall(args); }});
}

void PhToolCatalog::installCommandTools() {
  add({"command_execute",
       "Run one of the engine's editing commands: this is how the project is "
       "changed, and every command can be taken back (Ctrl+Z). Find them with "
       "engine_list_types { base: \"Command\" } and read their arguments with "
       "engine_describe_type; objects are named by id. Params: { type: "
       "<command type>, args?: [], kwargs?: {} }. Creating a node is "
       "CreateNode3dCommand { parent, name }, adding a component "
       "AddComponent3dCommand { node, componentType }, deleting "
       "DeleteNode3dCommand { node }.",
       [] {
         Json schema = objectSchema({"type"});
         schema["properties"]["args"] = {{"type", "array"}};
         schema["properties"]["kwargs"] = {{"type", "object"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         const std::string typeName = args.at("type").get<std::string>();
         PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
         PhTypeInfo *base = PhTypeRegistry::getTypeByName("Command");
         if (!type || !base || !PhTypeRegistry::isDerivedFrom(type, base))
           throw std::runtime_error(typeName + " is not an editing command");

         // The command names what it acts on, so its arguments say which
         // scene's thread it has to run on.
         std::shared_ptr<PhSceneRuntime> runtime;
         if (auto *server = sceneServer()) {
           for (const std::string &id : referencedIds(args))
             if ((runtime = server->findRuntimeForObject(id)))
               break;
         }

         auto *commands =
             PhEngine::getInstance().getSubsystem<PhCommandServer>();
         std::string error;
         auto run = [&] {
           PhVariant created;
           try {
             created = PhReflectionRpc::createInstance(*type, args);
           } catch (const PhJsonRpcPeer::Error &e) {
             error = e.message;
             return;
           }
           auto instance = created.getObjectRef();
           PhCommand *command = commandOf(*type, instance.get());
           if (!command) {
             error = "could not create " + typeName;
             return;
           }
           // The reflected instance owns itself; the history holds it through
           // an alias so undo still has a command to call.
           auto owned =
               std::shared_ptr<PhCommand>(std::move(instance), command);
           if (commands)
             commands->execute(
                 std::make_unique<PhSharedCommand>(std::move(owned)));
           else
             owned->execute();
         };
         if (runtime)
           runtime->runTaskSync([&](PhScene &) { run(); });
         else
           run(); // a command that touches no scene object (settings, assets)
         if (!error.empty())
           throw std::runtime_error(error);
         return true;
       }});
}

namespace {

PhSettingsServer *settingsServer() {
  auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  if (!server)
    throw std::runtime_error("settings server unavailable");
  return server;
}

// A section by reflected type name, e.g. "GpuSettings".
PhTypeInfo *settingsSection(const PhToolCatalog::Json &args) {
  const std::string name = args.value("section", std::string{});
  if (name.empty())
    throw std::runtime_error("section is required");
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
  if (!type || !settingsServer()->getSection(type))
    throw std::runtime_error("no such settings section: " + name);
  return type;
}

bool isSecret(const PhPropertyInfo *property) {
  return property && property->metaBool(PhMeta::Secret);
}

} // namespace

void PhToolCatalog::installSettingsTools() {
  add({"settings_list",
       "List the settings sections. Each reports its storage scope (Project = "
       "committed with the project, User = personal to this machine) and its "
       "domain (Runtime = honoured by the engine, Editor = by the GUI only).",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) -> Json {
         Json sections = Json::array();
         for (PhTypeInfo *type : settingsServer()->getSections()) {
           Json properties = Json::array();
           for (const auto &property : type->getProperties())
             properties.push_back(
                 {{"name", property.getName()},
                  {"type", property.getType() ? property.getType()->getName()
                                              : std::string{}},
                  {"readonly", property.isReadOnly()},
                  {"secret", isSecret(&property)}});
           sections.push_back(
               {{"section", type->getName()},
                {"scope", std::string(phSettingsScopeName(
                              PhSettingsServer::scopeOf(type)))},
                {"domain", std::string(phSettingsDomainName(
                               PhSettingsServer::domainOf(type)))},
                {"description", type->metaString(PhMeta::Description)},
                {"properties", properties}});
         }
         return sections;
       },
       true});

  add({"settings_get",
       "Read a settings section's values. A property marked secret reports "
       "whether it is set, never what it is set to.",
       [] {
         Json schema{{"type", "object"},
                     {"properties",
                      {{"section", {{"type", "string"}}},
                       {"property", {{"type", "string"}}}}},
                     {"required", Json::array({"section"})}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         PhTypeInfo *type = settingsSection(args);
         void *section = settingsServer()->getSection(type);
         const std::string one = args.value("property", std::string{});

         Json values = Json::object();
         for (const auto &property : type->getProperties()) {
           if (!one.empty() && property.getName() != one)
             continue;
           values[property.getName()] =
               PhReflectionRpc::toJson(property, section);
         }
         if (!one.empty() && values.empty())
           throw std::runtime_error("no such property: " + one);
         return values;
       },
       true});

  add({"settings_set",
       "Change a setting. Applies at once and is written to the file its scope "
       "owns. Refuses secrets: a credential is set by the person who owns it.",
       [] {
         Json schema{
             {"type", "object"},
             {"properties",
              {{"section", {{"type", "string"}}},
               {"property", {{"type", "string"}}},
               {"value", Json::object()}}},
             {"required", Json::array({"section", "property", "value"})}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         PhTypeInfo *type = settingsSection(args);
         const std::string name = args.value("property", std::string{});
         PhPropertyInfo *property = type->getProperty(name);
         if (!property)
           throw std::runtime_error("no such property: " + name);
         if (property->isReadOnly())
           throw std::runtime_error("property is read-only: " + name);
         // Writing is refused as well as reading: an agent that could set a
         // token could point the editor at a host of its choosing.
         if (isSecret(property))
           throw std::runtime_error("property is a secret and cannot be set "
                                    "through a tool: " +
                                    name);

         auto *server = settingsServer();
         if (!server->setValue(type, name, reflect([&] {
                                 return PhReflectionRpc::fromJson(
                                     args.at("value"), *property,
                                     server->getSection(type));
                               })))
           throw std::runtime_error("could not set property: " + name);
         server->saveScope(PhSettingsServer::scopeOf(type));

         return Json{{"section", type->getName()},
                     {"property", name},
                     {"value", PhReflectionRpc::toJson(property->getValue(
                                   server->getSection(type)))}};
       }});
}

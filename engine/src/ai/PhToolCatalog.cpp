#include "ai/PhToolCatalog.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/PhCommand.hpp"
#include "command/PhCommandServer.hpp"
#include "command/PhReflectedCommand.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhNode.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhReflectionRpc.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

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

bool PhToolCatalog::isForAnyThread(const std::string &name,
                                   const Json &args) const {
  const Tool *tool = find(name);
  return tool && (tool->anyThread ||
                  (tool->anyThreadWhen && tool->anyThreadWhen(args)));
}

PhToolCatalog::Json PhToolCatalog::listJson() const {
  Json list = Json::array();
  for (const auto &[name, tool] : _impl->tools) {
    list.push(Json::object(
        {{"name", tool.name},
         {"description", tool.description},
         {"inputSchema", tool.inputSchema.isNull()
                             ? Json::object({{"type", "object"}})
                             : tool.inputSchema},
         {"annotations", Json::object({{"readOnlyHint", tool.readOnly}})}}));
  }
  return list;
}

PhToolCatalog::Json PhToolCatalog::call(const std::string &name,
                                        const Json &args) const {
  const Tool *tool = find(name);
  if (!tool)
    throw std::out_of_range("unknown tool: " + name);
  return tool->handler(args.isNull() ? Json::object() : args);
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

// { "type": <type> }: the schema of one plain value.
PhToolCatalog::Json typed(const char *type) {
  return PhToolCatalog::Json::object({{"type", type}});
}

PhToolCatalog::Json objectSchema(std::vector<const char *> required) {
  using Json = PhToolCatalog::Json;
  Json props = Json::object();
  for (const char *name : required)
    props[name] = typed("string");
  return Json::object({{"type", "object"},
                       {"properties", std::move(props)},
                       {"required", Json::arrayOf(required)}});
}

// What the object_* tools act on: { object: <id> }, { subsystem: <name> } or
// { settings: <section> }, plus the named required fields.
PhToolCatalog::Json targetSchema(std::vector<const char *> required) {
  using Json = PhToolCatalog::Json;
  Json schema = objectSchema(std::move(required));
  schema["properties"]["object"] = typed("string");
  schema["properties"]["subsystem"] = typed("string");
  schema["properties"]["settings"] = typed("string");
  return schema;
}

// Every id an argument names, so the runtime that owns them can be found.
PhSceneServer *sceneServer() {
  return PhEngine::instance().findSubsystem<PhSceneServer>();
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
      images.push(Json::object({{"type", "image"},
                                {"data", std::move(encoded["data"])},
                                {"mimeType", encoded["mimeType"]}}));
      return Json::object(
          {{"$image", Json::object({{"attached", images.size()},
                                    {"width", encoded["width"]},
                                    {"height", encoded["height"]}})}});
    });
    result = reflect(fn);
  }
  if (images.empty())
    return result;
  Json content = Json::array(
      {Json::object({{"type", "text"}, {"text", result.toJson()}})});
  for (auto &image : images.elements())
    content.push(std::move(image));
  return Json::object({{"content", std::move(content)}});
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
      target.typeInfo()->resolveProperty(name, &target, &owner);
  if (!prop)
    throw std::runtime_error("no property: " + name);
  // What the reflection RPC refuses, an edit refuses too.
  if (prop->meta(PhMeta::Secret))
    throw std::runtime_error(name +
                             " is a secret and cannot be set from outside");
  if (prop->meta(PhMeta::LocalOnly))
    throw std::runtime_error(name + " can only be changed at this machine");
  return reflect(
      [&] { return PhReflectionRpc::fromJson(value, *prop, owner); });
}

// The resource an id names, opened and loaded if nobody had yet (as the
// reflection RPC addresses it). Null for anything else.
PhResource *resourceFor(const std::string &id) {
  if (id.empty())
    return nullptr;
  PhObject *object = PhObjectRegistry::find(id).get();
  if (!object &&
      PhAssetServer::referenceResolver().resolve(id, nullptr).isValid()) {
    object = PhObjectRegistry::find(id).get();
    if (auto *resource = dynamic_cast<PhResource *>(object))
      resource->load();
  }
  return dynamic_cast<PhResource *>(object);
}

void rethrowAsRuntimeError(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const PhJsonRpcPeer::Error &e) {
    throw std::runtime_error(e.message);
  }
}

// Set a property as the property panel does: one undoable step through
// PhPropertyEditSession. A scene object is edited on the thread that owns it
// and honours its edit lock; a resource is edited here, and its users follow
// (phPropertyEdited). A subsystem or a settings section is written directly.
PhToolCatalog::Json setProperty(const PhToolCatalog::Json &args) {
  const std::string objectId = args.value("object", std::string());
  const std::string propName = args.value("property", std::string());
  if (propName.empty())
    throw std::runtime_error("'property' must be a property name");
  if (!args.has("value"))
    throw std::runtime_error("missing 'value'");
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = sceneServer(); server && !objectId.empty())
    runtime = server->findRuntimeForObject(objectId);
  if (!runtime) {
    PhResource *resource = resourceFor(objectId);
    if (!resource)
      return reflect([&] { return PhReflectionRpc::setProperty(args); });
    PhPropertyEditSession session;
    session.apply(commands, resource, propName,
                  valueFor(*resource, propName, args["value"]));
    return true;
  }

  bool applied = false;
  bool locked = false;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      PhObject *target = PhObjectRegistry::find(objectId).get();
      if (!target)
        return;
      if (auto *so = dynamic_cast<PhNode *>(target);
          so && so->isPropertyLocked(propName)) {
        locked = true;
        return;
      }
      PhPropertyEditSession session;
      session.apply(commands, target, propName,
                    valueFor(*target, propName, args["value"]));
      applied = true;
    } catch (...) {
      error = std::current_exception();
    }
  });
  if (error)
    rethrowAsRuntimeError(error);
  if (locked)
    throw std::runtime_error("'" + propName + "' is locked on " + objectId);
  if (!applied)
    throw std::runtime_error("object not found: " + objectId);
  return true;
}

PhToolCatalog::Json setProperties(const PhToolCatalog::Json &args) {
  const std::string objectId = args.value("object", std::string());
  std::shared_ptr<PhSceneRuntime> runtime;
  if (auto *server = sceneServer(); server && !objectId.empty())
    runtime = server->findRuntimeForObject(objectId);
  if (!args["values"].isObject())
    throw std::runtime_error("'values' must be an object");
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();

  if (!runtime) {
    PhResource *resource = resourceFor(objectId);
    if (!resource)
      return reflect([&] { return PhReflectionRpc::setProperties(args); });
    PhCommandGroupScope group(commands, args["values"].size(),
                              "Set properties");
    for (const auto &[name, value] : args["values"].members()) {
      PhPropertyEditSession session;
      session.apply(commands, resource, name, valueFor(*resource, name, value));
    }
    return true;
  }

  bool applied = false;
  bool locked = false;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      PhObject *target = PhObjectRegistry::find(objectId).get();
      if (!target)
        return;
      if (auto *so = dynamic_cast<PhNode *>(target))
        for (const auto &[name, value] : args["values"].members())
          if (so->isPropertyLocked(name)) {
            locked = true;
            return;
          }

      if (commands)
        commands->beginGroup("Set properties");
      try {
        for (const auto &[name, value] : args["values"].members()) {
          PhPropertyEditSession session;
          session.apply(commands, target, name, valueFor(*target, name, value));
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
    throw std::runtime_error("a lock on " + objectId +
                             " covers these properties");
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
         schema["properties"]["base"] = typed("string");
         schema["properties"]["constructibleOnly"] = typed("boolean");
         schema["properties"]["includeAbstract"] = typed("boolean");
         schema["properties"]["includeEnums"] = typed("boolean");
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::listTypes(args); });
       },
       true});

  add({"engine_list_enums", "List all reflected engine enum names.",
       Json::object({{"type", "object"}, {"properties", Json::object()}}),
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
       "live object, or an asset, opened on demand), { subsystem: <name> } (an "
       "engine service such as SceneServer, AssetServer, PluginServer, "
       "ProviderServer or CommandServer; engine_list_types { base: "
       "\"Subsystem\" } lists them -- or \"Engine\" itself: the project it "
       "runs and what it was started with) or { settings: <section> } (one "
       "settings "
       "section; SettingsServer.sections() lists them). Start here to find the "
       "methods that answer a question about the engine.",
       targetSchema({}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::describeObject);
       },
       true});

  add({"object_get",
       "Read a property of a target: { object: <id> }, { subsystem: <name> } "
       "or { settings: <section> }. Enums read as names; a secret reads only "
       "as <set> or <unset>.",
       targetSchema({"property"}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperty);
       },
       true});

  add({"object_get_many",
       "Read several properties of a target ({ object }, { subsystem } or "
       "{ settings }). If properties is omitted, all reflected properties are "
       "returned -- a whole settings section in one call.",
       [] {
         Json schema = targetSchema({});
         schema["properties"]["properties"] =
             Json::object({{"type", "array"}, {"items", typed("string")}});
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperties);
       },
       true});

  add({"object_set",
       "Set a property of a target ({ object }, { subsystem } or "
       "{ settings }); undoable for scene objects. A settings section is "
       "written through its server, so the value applies at once and its file "
       "is saved. Secrets are refused: a credential is set by the person who "
       "owns it.",
       [] {
         Json schema = targetSchema({"property"});
         schema["properties"]["value"] = Json::object();
         schema["required"].push("value");
         return schema;
       }(),
       [](const Json &args) { return setProperty(args); }});

  add({"object_set_many",
       "Set several properties of a target ({ object }, { subsystem } or "
       "{ settings }); one undo step for scene objects.",
       [] {
         Json schema = targetSchema({"values"});
         schema["properties"]["values"] = typed("object");
         return schema;
       }(),
       [](const Json &args) { return setProperties(args); }});

  // Constants and free functions belong to no type, so modules are the only
  // way an agent can reach them.
  add({"engine_list_modules",
       "List reflected module names. Modules hold constants and free functions "
       "that belong to no type, plus the types declared in them.",
       Json::object({{"type", "object"}, {"properties", Json::object()}}),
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
       "Call a module free function: e.g. Physics.providers (the physics "
       "backends and what each simulates), CV.faceMethodNames, "
       "ML.backendNames. Params: { module, function, args:[], kwargs:{} }.",
       [] {
         Json schema = objectSchema({"module", "function"});
         schema["properties"]["args"] = typed("array");
         schema["properties"]["kwargs"] = typed("object");
         return schema;
       }(),
       [](const Json &args) {
         return withImages([&] { return PhReflectionRpc::callFunction(args); });
       }});

  add({"object_call",
       "Call a reflected method: on { object: <id> } (a live object, or an "
       "asset, opened on demand), on { subsystem: <name> } (an engine service: "
       "e.g. Engine.config, SceneServer.sceneInfos, "
       "AssetServer.allAssets, PluginServer."
       "plugins, ProviderServer.getNames, CommandServer.undo, "
       "ScriptingServer.runString to write and run Python, SceneServer.capture "
       "to see a scene, PreviewServer.thumbnail to see an asset, "
       "AssetSourceServer.find and add to get a model, a material or an "
       "environment from an asset site), or a static "
       "method of { type }. Images in the result come back as images. Params: "
       "{ object|subsystem|type, method, args:[], "
       "kwargs:{} }. object_describe shows what a target offers.",
       [] {
         Json schema = targetSchema({"method"});
         schema["properties"]["type"] = typed("string");
         schema["properties"]["args"] = typed("array");
         schema["properties"]["kwargs"] = typed("object");
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::callMethod);
       },
       false,
       [](const Json &args) { return PhReflectionRpc::isReadOnlyCall(args); },
       false,
       [](const Json &args) { return PhReflectionRpc::isWaitingCall(args); }});

  // Signals: a caller that can only ask (an MCP client) watches one and asks
  // for what it heard. object_describe lists a target's signals.
  add({"object_watch",
       "Start hearing a signal of { object: <id> } or { subsystem: <name> } "
       "(e.g. SceneServer opened / stateChanged, CommandServer "
       "historyChanged, AssetServer changed). Returns a watch id for "
       "object_events. Params: { object|subsystem, signal }.",
       [] {
         Json schema = objectSchema({"signal"});
         schema["properties"]["object"] = typed("string");
         schema["properties"]["subsystem"] = typed("string");
         schema["properties"]["signal"] = typed("string");
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::watchSignal(args); });
       },
       true});

  add({"object_events",
       "What a watch heard since last asked, oldest first, and how many were "
       "dropped (it keeps 1000). wait_ms waits up to that long (30000 at "
       "most) for the first one: how to wait for a scene to open or a run to "
       "end. A watch not asked about for ten minutes goes. Params: "
       "{ watch, wait_ms? }.",
       [] {
         Json schema = objectSchema({"watch"});
         schema["properties"]["watch"] = typed("string");
         schema["properties"]["wait_ms"] = typed("integer");
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::watchedEvents(args); });
       },
       true,
       {},
       /*anyThread=*/true});

  add({"object_unwatch", "Stop a watch. Params: { watch }.",
       [] {
         Json schema = objectSchema({"watch"});
         schema["properties"]["watch"] = typed("string");
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::unwatchSignal(args); });
       },
       true});
}

void PhToolCatalog::installCommandTools() {
  add({"command_execute",
       "Run one of the engine's editing commands: this is how the project is "
       "changed, and every command can be taken back (Ctrl+Z). Find them with "
       "engine_list_types { base: \"Command\" } and read their arguments with "
       "engine_describe_type; objects are named by id. Params: { type: "
       "<command type>, args?: [], kwargs?: {} }. Creating a node is "
       "CreateNodeCommand { parent, name }, adding a component "
       "AddComponentCommand { node, componentType }, deleting "
       "DeleteNodeCommand { node }.",
       [] {
         Json schema = objectSchema({"type"});
         schema["properties"]["args"] = typed("array");
         schema["properties"]["kwargs"] = typed("object");
         return schema;
       }(),
       [](const Json &args) -> Json {
         std::string error;
         if (!phExecuteCommand(args.value("type", std::string()), args, &error))
           throw std::runtime_error(error);
         return true;
       }});
}

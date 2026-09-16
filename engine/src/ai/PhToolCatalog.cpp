#include "PhToolCatalog.hpp"
#include "PhAddGraphNodeCommand.hpp"
#include "PhAsset.hpp"
#include "PhAssetServer.hpp"
#include "PhBase64.hpp"
#include "PhCommandServer.hpp"
#include "PhConnectGraphCommand.hpp"
#include "PhDeleteNodeCommand.hpp"
#include "PhEngine.hpp"
#include "PhFile.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhImageOps.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshProjection.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhPhysicsServer.hpp"
#include "PhPluginServer.hpp"
#include "PhPreviewServer.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflectionRpc.hpp"
#include "PhRemoveGraphNodeCommand.hpp"
#include "PhResourceContainer.hpp"
#include "PhResourceServer.hpp"
#include "PhScene.hpp"
#include "PhSceneCapture.hpp"
#include "PhSceneObject.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include "PhTensor.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <exception>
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

// A node of this scene, by id. The scene is checked as well as the type: an id
// resolves process-wide, and a node of another scene is not this one's to
// touch.
template <typename NodeT>
NodeT *sceneNode(PhScene &scene, const std::string &id) {
  auto *node = dynamic_cast<NodeT *>(PhObjectRegistry::resolve(id));
  return node && node->getScene() == &scene ? node : nullptr;
}

PhSceneServer *sceneServer() {
  return PhEngine::getInstance().getSubsystem<PhSceneServer>();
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
  if (!runtime)
    return reflect([&] { return fn(params); });

  PhToolCatalog::Json result;
  std::exception_ptr error;
  runtime->runTaskSync([&](PhScene &) {
    try {
      result = fn(params);
    } catch (...) {
      error = std::current_exception();
    }
  });
  if (error) {
    try {
      std::rethrow_exception(error);
    } catch (const PhJsonRpcPeer::Error &e) {
      throw std::runtime_error(e.message);
    }
  }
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
       "Describe a live object addressed by id, including reflected properties "
       "and methods.",
       objectSchema({"object"}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::describeObject);
       },
       true});

  add({"object_get", "Get a property value from a live object addressed by id.",
       objectSchema({"object", "property"}),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperty);
       },
       true});

  add({"object_get_many",
       "Get multiple property values from a live object addressed by id. If "
       "properties is omitted, all reflected properties are returned.",
       [] {
         Json schema = objectSchema({"object"});
         schema["properties"]["properties"] = {{"type", "array"},
                                               {"items", {{"type", "string"}}}};
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::getProperties);
       },
       true});

  add({"object_set",
       "Set a property on a live object addressed by id (undoable for scene "
       "objects).",
       [] {
         Json schema = objectSchema({"object", "property"});
         schema["properties"]["value"] = Json::object();
         schema["required"].push_back("value");
         return schema;
       }(),
       [](const Json &args) { return setProperty(args); }});

  add({"object_set_many",
       "Set multiple properties on a live object addressed by id (grouped into "
       "one undo step for scene objects).",
       [] {
         Json schema = objectSchema({"object", "values"});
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
         return reflect([&] { return PhReflectionRpc::callFunction(args); });
       }});

  add({"object_call",
       "Invoke a reflected method on a live object (by id) or static method on "
       "a type. Params: { object|type, method, args:[], kwargs:{} }.",
       [] {
         Json schema = objectSchema({"method"});
         schema["properties"]["object"] = {{"type", "string"}};
         schema["properties"]["type"] = {{"type", "string"}};
         schema["properties"]["args"] = {{"type", "array"}};
         schema["properties"]["kwargs"] = {{"type", "object"}};
         return schema;
       }(),
       [](const Json &args) {
         return runReflection(args, &PhReflectionRpc::callMethod);
       }});
}

namespace {

const char *sceneTypeName(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return "3d";
  case PhScene::SceneType::Scene2D:
    return "2d";
  case PhScene::SceneType::SceneGraph:
    return "graph";
  case PhScene::SceneType::Custom:
    return "custom";
  }
  return "custom";
}

const char *sceneStateName(PhScene::SceneState state) {
  switch (state) {
  case PhScene::SceneState::Stopped:
    return "stopped";
  case PhScene::SceneState::Running:
    return "running";
  case PhScene::SceneState::Paused:
    return "paused";
  }
  return "stopped";
}

PhToolCatalog::Json entryToJson(const PhSceneObjectDirectoryEntry &e) {
  using Json = PhToolCatalog::Json;
  Json props = Json::object();
  for (const auto &[name, value] : e.propertyValues)
    props[name] = PhReflectionRpc::toJson(value);
  return Json{{"id", e.id},
              {"parentId", e.parentId},
              {"name", e.name},
              {"kind", e.objectKind},
              {"type", e.typeName},
              {"tag", e.tag},
              {"siblingIndex", e.siblingIndex},
              {"active", e.active},
              {"locked", e.locked},
              {"editableProperties", e.editableProperties},
              {"unsupportedFeature", e.unsupportedFeature},
              {"unsupportedProperties", e.unsupportedProperties},
              {"properties", props}};
}

// Pick a port by name, or the first one when name is empty.
PhGraphPort *pickPort(const std::vector<PhGraphPort *> &ports,
                      const std::string &name) {
  if (ports.empty())
    return nullptr;
  if (name.empty())
    return ports.front();
  for (auto *p : ports)
    if (p->getName() == name)
      return p;
  return nullptr;
}

std::string portNames(const std::vector<PhGraphPort *> &ports) {
  std::string s;
  for (auto *p : ports) {
    if (!s.empty())
      s += ", ";
    s += p->getName();
  }
  return s;
}

PhToolCatalog::Json nodePortsJson(const PhGraphNode &node) {
  PhToolCatalog::Json ports = PhToolCatalog::Json::array();
  for (auto *p : node.getAllPorts())
    ports.push_back({{"id", p->getId()},
                     {"name", p->getName()},
                     {"direction", p->isInput() ? "input" : "output"},
                     {"dataType", p->dataType()}});
  return ports;
}

} // namespace

namespace {

PhVector3f vectorArg(const PhToolCatalog::Json &json, const char *what);

// An image as an MCP image block, shrunk to what a model can take in whole.
PhToolCatalog::Json imageBlock(const PhImage &source) {
  std::shared_ptr<PhImage> converted;
  const PhImage *image = &source;
  if (image->format() != PhPixelFormat::RGBA8 &&
      image->format() != PhPixelFormat::RGB8) {
    converted = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
    if (!converted)
      throw std::runtime_error("the image's pixel format cannot be shown");
    image = converted.get();
  }
  constexpr int kLongest = 1568;
  const int longest = std::max(image->width(), image->height());
  if (longest > kLongest) {
    const float scale = static_cast<float>(kLongest) / longest;
    converted = PhImageOps::resize(
        *image, std::max(1, static_cast<int>(image->width() * scale)),
        std::max(1, static_cast<int>(image->height() * scale)));
    image = converted.get();
  }
  PhByteArray png;
  if (!image->encode("png", png))
    throw std::runtime_error("could not encode the image");
  return {{"type", "image"},
          {"data", phBase64Encode(png.data(), png.size())},
          {"mimeType", "image/png"}};
}

PhToolCatalog::Json withText(PhToolCatalog::Json info,
                             std::optional<PhToolCatalog::Json> image = {}) {
  PhToolCatalog::Json content =
      PhToolCatalog::Json::array({{{"type", "text"}, {"text", info.dump()}}});
  if (image)
    content.push_back(std::move(*image));
  return {{"content", std::move(content)}};
}

} // namespace

void PhToolCatalog::installSceneTools() {
  add({"scene_render",
       "See a live scene, unsaved edits and play state included. 3D: through "
       "the editor's view (default), a camera / panoramic camera / projector "
       "id (what it sees or throws), or a free eye {position, target, "
       "fieldOfView?}. 2D: the editor's view (default), a world region {x, y, "
       "width, height}, or a canvas / output node id for exactly what it "
       "shows, at its own resolution. Params: { scene?, view?: <id>, "
       "position?, "
       "target?, fieldOfView?, region?, size? (longest side px, default 768), "
       "overlays? (grid, gizmos; default false) }. Returns the image and how "
       "it was taken.",
       [] {
         Json schema = objectSchema({});
         auto &props = schema["properties"];
         props["scene"] = {{"type", "string"}};
         props["view"] = {{"type", "string"}};
         props["position"] = {{"type", "object"}};
         props["target"] = {{"type", "object"}};
         props["fieldOfView"] = {{"type", "number"}};
         props["region"] = {{"type", "object"}};
         props["size"] = {{"type", "integer"}};
         props["overlays"] = {{"type", "boolean"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         PhSceneCaptureRequest request;
         request.viewId = args.value("view", std::string());
         std::shared_ptr<PhSceneRuntime> runtime;
         if (args.contains("scene"))
           runtime =
               server->getRuntimeForSceneId(args["scene"].get<std::string>());
         else if (!request.viewId.empty())
           runtime = server->findRuntimeForObject(request.viewId);
         if (!runtime)
           throw std::runtime_error(
               "name a loaded scene, or a view that belongs to one");

         if (args.contains("position") || args.contains("target")) {
           if (!args.contains("position") || !args.contains("target"))
             throw std::runtime_error("a free view needs position and target");
           request.position = vectorArg(args["position"], "position");
           request.target = vectorArg(args["target"], "target");
         }
         request.fieldOfView = args.value("fieldOfView", 60.0f);
         if (args.contains("region")) {
           const Json &r = args["region"];
           request.region =
               PhRectf(r.value("x", 0.0f), r.value("y", 0.0f),
                       r.value("width", 0.0f), r.value("height", 0.0f));
         }
         request.size = args.value("size", 768);
         request.overlays = args.value("overlays", false);

         PhSceneCaptureResult result;
         runtime->runTaskSync([&](PhScene &scene) {
           result = PhSceneCapture::capture(scene, request,
                                            runtime->renderRequests());
         });
         if (!result.image)
           throw std::runtime_error(
               result.error.empty() ? "nothing was rendered" : result.error);
         Json info = result.view;
         info["width"] = result.image->width();
         info["height"] = result.image->height();
         return withText(std::move(info), imageBlock(*result.image));
       },
       true});

  add({"graph_port_value",
       "Read what is flowing through a graph node's port right now: an image "
       "comes back as an image, a tensor as its shape and statistics, anything "
       "else as its value. Params: { node: <id>, port: <name or id> }.",
       objectSchema({"node", "port"}),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         const std::string nodeId = args.at("node").get<std::string>();
         const std::string portName = args.at("port").get<std::string>();
         auto runtime = server ? server->findRuntimeForObject(nodeId) : nullptr;
         if (!runtime)
           throw std::runtime_error("no graph node with the id " + nodeId);

         Json info;
         PhVariant value;
         bool found = false;
         std::string ports;
         runtime->runTaskSync([&](PhScene &) {
           auto *node =
               dynamic_cast<PhGraphNode *>(PhObjectRegistry::resolve(nodeId));
           if (!node)
             return;
           PhGraphPort *port = node->findPortByName(portName);
           if (!port)
             port = node->findPort(portName);
           if (!port) {
             for (auto *candidate : node->getAllPorts())
               ports += (ports.empty() ? "" : ", ") + candidate->getName();
             return;
           }
           found = true;
           value = port->value(); // shares, never copies, pixels
           info = {{"node", nodeId},
                   {"port", port->getName()},
                   {"direction", port->isInput() ? "input" : "output"},
                   {"dataType", port->dataType()},
                   {"revision", port->revision()}};
         });
         if (!found)
           throw std::runtime_error(ports.empty()
                                        ? "no graph node with the id " + nodeId
                                        : "no port " + portName +
                                              " (ports: " + ports + ")");

         if (auto image = value.getAs<PhImage>()) {
           info["kind"] = "image";
           info["width"] = image->width();
           info["height"] = image->height();
           return withText(std::move(info), imageBlock(*image));
         }
         if (auto tensor = value.getAs<PhTensor>()) {
           info["kind"] = "tensor";
           info["shape"] = tensor->shape();
           info["dtype"] = phDTypeName(tensor->dtype());
           if (const float *data = tensor->floatData();
               data && tensor->elementCount() > 0) {
             const int64_t count = tensor->elementCount();
             double sum = 0.0;
             float lo = data[0], hi = data[0];
             for (int64_t i = 0; i < count; ++i) {
               lo = std::min(lo, data[i]);
               hi = std::max(hi, data[i]);
               sum += data[i];
             }
             info["min"] = lo;
             info["max"] = hi;
             info["mean"] = sum / static_cast<double>(count);
             info["first"] =
                 std::vector<float>(data, data + std::min<int64_t>(count, 16));
           }
           return withText(std::move(info));
         }
         info["kind"] = "value";
         info["value"] = PhReflectionRpc::toJson(value);
         return withText(std::move(info));
       },
       true});

  add({"physics_list_backends",
       "List the registered physics backends and what each can simulate. Use "
       "this before choosing a backend for a scene: a model built on joints or "
       "tendons only behaves correctly on one that supports them.",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) -> Json {
         auto *server = PhEngine::getInstance().getSubsystem<PhPhysicsServer>();
         if (!server)
           throw std::runtime_error("physics server unavailable");
         static constexpr PhPhysicsFeature kAll[] = {
             PhPhysicsFeature::RigidBodies,
             PhPhysicsFeature::Joints,
             PhPhysicsFeature::Articulations,
             PhPhysicsFeature::Triggers,
             PhPhysicsFeature::Raycasts,
             PhPhysicsFeature::ContinuousCollision,
             PhPhysicsFeature::Deterministic,
             PhPhysicsFeature::Actuators,
             PhPhysicsFeature::Tendons,
             PhPhysicsFeature::FluidDrag,
             PhPhysicsFeature::AxisLocks,
             PhPhysicsFeature::Sleeping,
             PhPhysicsFeature::MaterialCombine,
             PhPhysicsFeature::AerodynamicLift,
             PhPhysicsFeature::Deformables,
         };
         auto *fallback = server->getDefaultProvider();
         Json backends = Json::array();
         for (const auto &name : server->getProviderNames()) {
           auto *provider = server->getProvider(name);
           if (!provider)
             continue;
           const auto caps = provider->capabilities();
           Json features = Json::array();
           for (const auto feature : kAll)
             if (caps.supports(feature))
               features.push_back(phPhysicsFeatureName(feature));
           backends.push_back(
               {{"name", name},
                {"features", features},
                {"default", fallback && fallback->name() == name}});
         }
         return backends;
       },
       true});

  add({"scene_list",
       "List the engine's scenes (id, name, type, state, loaded, targetFps, "
       "currentFps).",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         Json scenes = Json::array();
         for (const auto &info : server->getSceneInfos()) {
           const auto runtime = server->getRuntimeForSceneId(info.id);
           scenes.push_back(
               {{"id", info.id},
                {"name", info.name},
                {"type", sceneTypeName(info.type)},
                {"state", sceneStateName(info.state)},
                {"loaded", info.loaded},
                {"targetFps", runtime ? runtime->getTargetFPS() : 0.0f},
                {"currentFps", runtime ? runtime->getCurrentFPS() : 0.0f}});
         }
         return scenes;
       },
       true});

  add({"scene_objects",
       "List a scene's object tree (id, parentId, name, kind, type, current "
       "properties; graph nodes also list their ports). Params: { scene: "
       "<sceneId> }.",
       objectSchema({"scene"}),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         const std::string sceneId = args.at("scene").get<std::string>();
         auto runtime = server->getRuntimeForSceneId(sceneId);
         if (!runtime)
           throw std::runtime_error("no runtime for scene: " + sceneId);
         auto directory = runtime->latestObjectDirectory();
         if (!directory)
           throw std::runtime_error("scene not loaded: " + sceneId);

         // For graph scenes, gather each node's ports on the runtime thread so
         // the agent can connect by exact port name/id.
         std::unordered_map<std::string, Json> portsByNode;
         if (server->getSceneTypeForId(sceneId) ==
             PhScene::SceneType::SceneGraph) {
           runtime->runTaskSync([&](PhScene &scene) {
             if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
               return;
             for (auto *node : static_cast<PhGraphScene &>(scene).getNodes())
               portsByNode[node->getId()] = nodePortsJson(*node);
           });
         }

         Json objects = Json::array();
         for (const auto &entry : directory->objects) {
           Json object = entryToJson(entry);
           auto it = portsByNode.find(entry.id);
           if (it != portsByNode.end())
             object["ports"] = it->second;
           objects.push_back(std::move(object));
         }
         return Json{{"rootId", directory->rootObjectId}, {"objects", objects}};
       },
       true});

  add({"scene_create_node",
       "Create a graph node of the given reflected type in a graph scene "
       "(undoable). Params: { scene: <sceneId>, type: <PhGraphNode subtype>, "
       "x?, y? }. Returns the new node id.",
       [] {
         Json schema = objectSchema({"scene", "type"});
         schema["properties"]["x"] = {{"type", "number"}};
         schema["properties"]["y"] = {{"type", "number"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         const std::string sceneId = args.at("scene").get<std::string>();
         const std::string typeName = args.at("type").get<std::string>();

         auto runtime = server->getRuntimeForSceneId(sceneId);
         if (!runtime)
           throw std::runtime_error("no runtime for scene: " + sceneId);
         if (server->getSceneTypeForId(sceneId) !=
             PhScene::SceneType::SceneGraph)
           throw std::runtime_error("not a graph scene: " + sceneId);

         std::shared_ptr<PhGraphNode> node;
         if (PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName)) {
           PhVariant v = ti->create(std::vector<PhVariant>{});
           if (auto sp = v.getObjectRef())
             node = std::static_pointer_cast<PhGraphNode>(sp);
         }
         if (!node)
           throw std::runtime_error("unknown graph node type: " + typeName);

         // Base nodes ship without ports; give a connectable default pair.
         if (node->getAllPorts().empty()) {
           node->addInput("in");
           node->addOutput("out");
         }
         node->setPosition({static_cast<float>(args.value("x", 0.0)),
                            static_cast<float>(args.value("y", 0.0))});

         const std::string nodeId = node->getId();
         auto *commands =
             PhEngine::getInstance().getSubsystem<PhCommandServer>();
         runtime->runTaskSync([commands, node](PhScene &scene) {
           if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
             return;
           auto &graph = static_cast<PhGraphScene &>(scene);
           if (commands)
             commands->execute(
                 std::make_unique<PhAddGraphNodeCommand>(&graph, node));
           else
             graph.addNode(node);
         });
         return Json{{"id", nodeId}, {"type", typeName}};
       }});

  add({"scene_connect_nodes",
       "Connect an output port of one graph node to an input port of another "
       "(undoable). Params: { scene, from: <nodeId>, to: <nodeId>, fromPort?, "
       "toPort? }. Ports default to the node's first output/input.",
       [] {
         Json schema = objectSchema({"scene", "from", "to"});
         schema["properties"]["fromPort"] = {{"type", "string"}};
         schema["properties"]["toPort"] = {{"type", "string"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         const std::string sceneId = args.at("scene").get<std::string>();
         auto runtime = server->getRuntimeForSceneId(sceneId);
         if (!runtime)
           throw std::runtime_error("no runtime for scene: " + sceneId);
         if (server->getSceneTypeForId(sceneId) !=
             PhScene::SceneType::SceneGraph)
           throw std::runtime_error("not a graph scene: " + sceneId);

         const std::string fromId = args.at("from").get<std::string>();
         const std::string toId = args.at("to").get<std::string>();
         const std::string fromPortName = args.value("fromPort", std::string());
         const std::string toPortName = args.value("toPort", std::string());
         auto *commands =
             PhEngine::getInstance().getSubsystem<PhCommandServer>();

         std::string error, outName, inName;
         runtime->runTaskSync([&](PhScene &scene) {
           if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
             return;
           auto &graph = static_cast<PhGraphScene &>(scene);
           auto *fromNode = graph.findNode(fromId);
           auto *toNode = graph.findNode(toId);
           if (!fromNode) {
             error = "from node not found: " + fromId;
             return;
           }
           if (!toNode) {
             error = "to node not found: " + toId;
             return;
           }
           auto *fromPort = pickPort(fromNode->getOutputs(), fromPortName);
           if (!fromPort) {
             error = "output port not found; available: " +
                     portNames(fromNode->getOutputs());
             return;
           }
           auto *toPort = pickPort(toNode->getInputs(), toPortName);
           if (!toPort) {
             error = "input port not found; available: " +
                     portNames(toNode->getInputs());
             return;
           }
           if (!graph.canConnect(fromPort, toPort)) {
             error = "ports cannot be connected (type/direction mismatch)";
             return;
           }
           outName = fromPort->getName();
           inName = toPort->getName();
           if (commands)
             commands->execute(std::make_unique<PhConnectGraphCommand>(
                 &graph, fromPort, toPort));
           else
             graph.connect(fromPort, toPort);
         });
         if (!error.empty())
           throw std::runtime_error(error);
         return Json{{"from", fromId},
                     {"fromPort", outName},
                     {"to", toId},
                     {"toPort", inName}};
       }});

  add({"scene_delete_node",
       "Delete a node and everything under it (undoable), in a 3D, 2D or graph "
       "scene. Params: { node: <nodeId>, scene? }.",
       [] {
         Json schema = objectSchema({"node"});
         schema["properties"]["scene"] = {{"type", "string"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         auto *server = sceneServer();
         if (!server)
           throw std::runtime_error("scene server unavailable");
         const std::string nodeId = args.at("node").get<std::string>();
         // The node says which scene it is in; `scene` is accepted for the
         // caller that has it to hand.
         auto runtime = server->findRuntimeForObject(nodeId);
         if (!runtime && args.contains("scene"))
           runtime =
               server->getRuntimeForSceneId(args["scene"].get<std::string>());
         if (!runtime)
           throw std::runtime_error("no scene holds the node " + nodeId);

         auto *commands =
             PhEngine::getInstance().getSubsystem<PhCommandServer>();
         bool found = false, locked = false;
         runtime->runTaskSync([&](PhScene &scene) {
           // Deleting is the same act in every kind of scene; only the command
           // that undoes it differs.
           if (scene.getSceneType() == PhScene::SceneType::SceneGraph) {
             auto &graph = static_cast<PhGraphScene &>(scene);
             auto *node = graph.findNode(nodeId);
             if (!node)
               return;
             found = true;
             if ((locked = node->isLockedInHierarchy()))
               return;
             if (commands)
               commands->execute(
                   std::make_unique<PhRemoveGraphNodeCommand>(&graph, node));
             else
               graph.removeNode(node);
             return;
           }
           if (auto *node = sceneNode<PhNode3d>(scene, nodeId)) {
             found = true;
             if ((locked = node->isLockedInHierarchy()) || !node->getParent())
               return;
             if (commands)
               commands->execute(
                   std::make_unique<PhDeleteNodeCommand<PhNode3d>>(node));
             else if (auto *parent = node->getParent()) {
               parent->removeChild(node);
               delete node;
             }
             return;
           }
           if (auto *node = sceneNode<PhNode2d>(scene, nodeId)) {
             found = true;
             if ((locked = node->isLockedInHierarchy()) || !node->getParent())
               return;
             if (commands)
               commands->execute(
                   std::make_unique<PhDeleteNodeCommand<PhNode2d>>(node));
             else if (auto *parent = node->getParent()) {
               parent->removeChild(node);
               delete node;
             }
           }
         });
         if (locked)
           throw std::runtime_error("node is locked: " + nodeId);
         if (!found)
           throw std::runtime_error("node not found: " + nodeId);
         return true;
       }});
}

namespace {
PhAssetServer *assetServer() {
  return PhEngine::getInstance().getSubsystem<PhAssetServer>();
}

// Resolve an "asset" argument that may be an asset id or a project path (with
// an optional "#<sub>" container-subresource fragment).
const PhAsset *resolveAssetArg(const std::string &ref, PhAsset &synthetic) {
  auto *as = assetServer();
  if (!as || ref.empty())
    return nullptr;
  const std::string base = PhSubAsset::ownerOf(ref);
  const PhAsset *owner = as->getById(base);
  if (!owner)
    owner = as->getByPath(base);
  if (!owner)
    return nullptr;
  if (!PhSubAsset::isSubAsset(ref))
    return owner;
  // Container subresource: synthesize an asset keyed by the global id, backed
  // by the owner's source.
  synthetic = *owner;
  synthetic.id = PhSubAsset::makeId(owner->id, PhSubAsset::localOf(ref));
  synthetic.typeName.clear();
  return &synthetic;
}

PhToolCatalog::Json vectorJson(const PhVector3f &v) {
  return {{"x", v.x()}, {"y", v.y()}, {"z", v.z()}};
}

// { x, y, z } or [x, y, z].
PhVector3f vectorArg(const PhToolCatalog::Json &json, const char *what) {
  if (json.is_array() && json.size() == 3)
    return {json[0].get<float>(), json[1].get<float>(), json[2].get<float>()};
  if (json.is_object())
    return {json.value("x", 0.0f), json.value("y", 0.0f),
            json.value("z", 0.0f)};
  throw std::runtime_error(std::string(what) +
                           " must be {x, y, z} or [x, y, z]");
}

bool isContainerType(const std::string &typeName) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *container = PhTypeRegistry::getTypeByName("ResourceContainer");
  return type && container && PhTypeRegistry::isDerivedFrom(type, container);
}

// The resource an asset argument names, opened: a whole asset, or a
// container's sub-resource ("<asset>#<local id>").
std::shared_ptr<PhResource> openResourceArg(const std::string &ref) {
  auto *as = assetServer();
  auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!as || !rs)
    throw std::runtime_error("asset server unavailable");
  PhAsset synthetic;
  const PhAsset *asset = resolveAssetArg(ref, synthetic);
  if (!asset)
    throw std::runtime_error("asset not found: " + ref);
  const std::string ownerId = PhSubAsset::ownerOf(asset->id);
  if (!rs->isCreated(asset->id))
    as->openAssetById(ownerId);
  std::shared_ptr<PhResource> resource = rs->getById(asset->id);
  if (!resource)
    throw std::runtime_error("could not open: " + ref);
  resource->load();
  return resource;
}

// A mesh argument: a mesh resource, or a model that holds exactly one mesh
// (an STL, say), so the common case needs no sub-resource id.
std::shared_ptr<PhMesh3dResource> openMeshArg(const std::string &ref) {
  std::shared_ptr<PhResource> resource = openResourceArg(ref);
  if (auto mesh = std::dynamic_pointer_cast<PhMesh3dResource>(resource))
    return mesh;
  if (auto container =
          std::dynamic_pointer_cast<PhResourceContainer>(resource)) {
    std::vector<std::string> meshes;
    for (const auto &entry : container->getResourceEntries())
      if (std::dynamic_pointer_cast<PhMesh3dResource>(entry.resource))
        meshes.push_back(PhSubAsset::makeId(resource->getId(), entry.id));
    if (meshes.size() == 1)
      return openMeshArg(meshes.front());
    std::string list;
    for (const auto &id : meshes)
      list += (list.empty() ? "" : ", ") + id;
    throw std::runtime_error(ref + " holds " + std::to_string(meshes.size()) +
                             " meshes; name one: " + list);
  }
  throw std::runtime_error("not a mesh: " + ref);
}
} // namespace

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
           // A credential never leaves the process. Whether one is configured
           // is still useful ("is the API key set?") and gives nothing away.
           if (isSecret(&property)) {
             const PhVariant value = property.getValue(section);
             values[property.getName()] =
                 value.isString() && !value.toString().empty() ? "<set>"
                                                               : "<unset>";
             continue;
           }
           values[property.getName()] =
               PhReflectionRpc::toJson(property.getValue(section));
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

void PhToolCatalog::installAssetTools() {
  add({"asset_list",
       "List the project's assets (id, name, type, path; container: true for a "
       "model with meshes/materials inside). Params: { container?: <id or "
       "path> } lists that model's contents instead, with the ids mesh and "
       "material properties take. Use an id or path with asset_thumbnail to "
       "view one.",
       Json{{"type", "object"},
            {"properties", {{"container", {{"type", "string"}}}}}},
       [](const Json &args) -> Json {
         auto *as = assetServer();
         if (!as)
           throw std::runtime_error("asset server unavailable");

         // A model's contents: the ids a mesh or material property takes.
         if (args.contains("container")) {
           const std::string ref = args["container"].get<std::string>();
           auto container = std::dynamic_pointer_cast<PhResourceContainer>(
               openResourceArg(ref));
           if (!container)
             throw std::runtime_error("not a container: " + ref);
           Json contents = Json::array();
           for (const auto &entry : container->getResourceEntries())
             contents.push_back(
                 {{"id", PhSubAsset::makeId(container->getId(), entry.id)},
                  {"name", entry.name},
                  {"type", entry.typeName}});
           return contents;
         }

         Json assets = Json::array();
         for (const PhAsset *asset : as->allAssets()) {
           Json item = {{"id", asset->id},
                        {"name", asset->originalName},
                        {"type", asset->typeName},
                        {"path", PhAssetServer::resolveSource(*asset)}};
           if (isContainerType(asset->typeName))
             item["container"] = true;
           assets.push_back(std::move(item));
         }
         return assets;
       },
       true});

  add({"mesh_describe",
       "Describe a mesh's geometry in its local coordinates (engine units are "
       "meters): bounds min/max/center/size and counts. Params: { mesh: <mesh "
       "id, or a model holding one mesh> }.",
       objectSchema({"mesh"}),
       [](const Json &args) -> Json {
         const auto resource = openMeshArg(args.at("mesh").get<std::string>());
         const PhMesh3d &mesh = *resource->getMesh();
         const PhAABB &bounds = mesh.getLocalBounds();
         const bool lines = mesh.getTopology() == PhMesh3d::Topology::Lines;
         Json result = {{"id", resource->getId()},
                        {"topology", lines ? "lines" : "triangles"},
                        {"vertexCount", mesh.getVertexCount()},
                        {lines ? "lineCount" : "triangleCount",
                         (mesh.getIndexCount() ? mesh.getIndexCount()
                                               : mesh.getVertexCount()) /
                             (lines ? 2 : 3)}};
         if (bounds.isValid())
           result["bounds"] = {
               {"min", vectorJson(bounds.min)},
               {"max", vectorJson(bounds.max)},
               {"center", vectorJson((bounds.min + bounds.max) * 0.5f)},
               {"size", vectorJson(bounds.max - bounds.min)}};
         return result;
       },
       true});

  add({"mesh_render",
       "Draw a mesh orthographically in its local coordinates and see it, to "
       "find features that have no name (a lens, a hole). Returns the image "
       "and the exact mapping: local = origin + x*right + y*down (+ depth*"
       "forward) for image pixel x, y. Grid lines mark tenths of the width and "
       "height. Params: { mesh, view?: front|back|left|right|top|bottom "
       "(default front: looking at the +Z side), direction?: {x,y,z} and up? "
       "instead of view, region?: {min:{x,y,z}, max:{x,y,z}} to zoom in or cut "
       "a section, size? (longest side px, default 768), shading?: "
       "shaded|depth|normal, probe?: [[x, y], ...] pixels to turn into the "
       "local surface point under them }. Zoom with region and probe the "
       "feature's center for a precise position.",
       [] {
         Json schema = objectSchema({"mesh"});
         auto &props = schema["properties"];
         props["view"] = {
             {"type", "string"},
             {"enum", {"front", "back", "left", "right", "top", "bottom"}}};
         props["direction"] = {{"type", "object"}};
         props["up"] = {{"type", "object"}};
         props["region"] = {{"type", "object"}};
         props["size"] = {{"type", "integer"}};
         props["shading"] = {{"type", "string"},
                             {"enum", {"shaded", "depth", "normal"}}};
         props["probe"] = {{"type", "array"}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         const auto resource = openMeshArg(args.at("mesh").get<std::string>());

         PhMeshProjection::View view;
         const std::string name = args.value("view", std::string("front"));
         static const std::map<std::string, std::pair<PhVector3f, PhVector3f>>
             kViews = {{"front", {{0, 0, -1}, {0, 1, 0}}},
                       {"back", {{0, 0, 1}, {0, 1, 0}}},
                       {"right", {{-1, 0, 0}, {0, 1, 0}}},
                       {"left", {{1, 0, 0}, {0, 1, 0}}},
                       {"top", {{0, -1, 0}, {0, 0, -1}}},
                       {"bottom", {{0, 1, 0}, {0, 0, 1}}}};
         const auto named = kViews.find(name);
         if (named == kViews.end())
           throw std::runtime_error("unknown view: " + name);
         view.direction = named->second.first;
         view.up = named->second.second;
         if (args.contains("direction")) {
           view.direction = vectorArg(args["direction"], "direction");
           view.up = PhVector3f(0, 1, 0);
         }
         if (args.contains("up"))
           view.up = vectorArg(args["up"], "up");
         if (args.contains("region")) {
           const Json &region = args["region"];
           PhAABB box;
           box.expand(vectorArg(region.at("min"), "region.min"));
           box.expand(vectorArg(region.at("max"), "region.max"));
           view.region = box;
         }
         view.size = std::clamp(args.value("size", 768), 64, 1568);
         const std::string shading =
             args.value("shading", std::string("shaded"));
         view.shading = shading == "depth" ? PhMeshProjection::Shading::Depth
                        : shading == "normal"
                            ? PhMeshProjection::Shading::Normal
                            : PhMeshProjection::Shading::Shaded;

         PhMeshProjection projection;
         if (!projection.render(*resource->getMesh(), view))
           throw std::runtime_error(
               "nothing to draw: the mesh has no triangles in that region, or "
               "direction is parallel to up");

         PhByteArray png;
         if (!projection.image().encode("png", png))
           throw std::runtime_error("could not encode the image");

         Json mapping = {{"width", projection.image().width()},
                         {"height", projection.image().height()},
                         {"pixelSize", projection.pixelSize()},
                         {"origin", vectorJson(projection.origin())},
                         {"right", vectorJson(projection.right())},
                         {"down", vectorJson(projection.down())},
                         {"forward", vectorJson(projection.forward())},
                         {"region",
                          {{"min", vectorJson(projection.region().min)},
                           {"max", vectorJson(projection.region().max)}}}};
         if (args.contains("probe")) {
           Json probes = Json::array();
           for (const auto &point : args["probe"]) {
             const float x = point.is_array() ? point.at(0).get<float>()
                                              : point.value("x", 0.0f);
             const float y = point.is_array() ? point.at(1).get<float>()
                                              : point.value("y", 0.0f);
             const auto hit = projection.probe(x, y);
             Json item = {{"pixel", {x, y}}, {"hit", hit.hit}};
             if (hit.hit) {
               item["position"] = vectorJson(hit.position);
               item["normal"] = vectorJson(hit.normal);
             }
             probes.push_back(std::move(item));
           }
           mapping["probe"] = std::move(probes);
         }
         return Json{
             {"content",
              Json::array({{{"type", "text"}, {"text", mapping.dump()}},
                           {{"type", "image"},
                            {"data", phBase64Encode(png.data(), png.size())},
                            {"mimeType", "image/png"}}})}};
       },
       true});

  add({"asset_thumbnail",
       "Render an asset's preview and return it as an image so you can see it. "
       "Params: { asset: <id or path, optionally '#<sub>' for a 3D model's "
       "mesh/material/texture>, size? (px, default 256) }.",
       [] {
         Json schema = Json{{"type", "object"},
                            {"properties",
                             {{"asset", {{"type", "string"}}},
                              {"size", {{"type", "integer"}}}}},
                            {"required", Json::array({"asset"})}};
         return schema;
       }(),
       [](const Json &args) -> Json {
         auto *ts = PhEngine::getInstance().getSubsystem<PhPreviewServer>();
         if (!ts)
           throw std::runtime_error("thumbnail server unavailable");
         const std::string ref = args.at("asset").get<std::string>();
         int size = args.value("size", 256);
         size = std::clamp(size, 16, 1024);

         PhAsset synthetic;
         const PhAsset *asset = resolveAssetArg(ref, synthetic);
         if (!asset)
           throw std::runtime_error("asset not found: " + ref);
         if (!ts->supports(*asset))
           throw std::runtime_error("no thumbnail for asset type: " + ref);

         const std::string path = ts->generateThumbnail(*asset, size);
         if (path.empty())
           throw std::runtime_error("thumbnail generation failed: " + ref);

         PhFile file(path);
         if (!file.open(PhFile::ReadOnly))
           throw std::runtime_error("cannot read thumbnail: " + path);
         const std::vector<uint8_t> bytes = file.readAllBytes();
         const std::string base64 = phBase64Encode(bytes.data(), bytes.size());
         // MCP image content block.
         return Json{{"content", Json::array({{{"type", "image"},
                                               {"data", base64},
                                               {"mimeType", "image/png"}}})}};
       },
       true});
}

namespace {

const char *pluginStateName(PhPluginState state) {
  switch (state) {
  case PhPluginState::Discovered:
    return "discovered";
  case PhPluginState::Disabled:
    return "disabled";
  case PhPluginState::Unsupported:
    return "unsupported";
  case PhPluginState::Incompatible:
    return "incompatible";
  case PhPluginState::Unresolved:
    return "unresolved";
  case PhPluginState::Failed:
    return "failed";
  case PhPluginState::Loaded:
    return "loaded";
  case PhPluginState::Active:
    return "active";
  }
  return "unknown";
}

PhPluginServer *pluginServer() {
  auto *server = PhEngine::getInstance().getSubsystem<PhPluginServer>();
  if (!server)
    throw std::runtime_error("no plugin server");
  return server;
}

} // namespace

void PhToolCatalog::installPluginTools() {
  add({"plugin_list",
       "List every plugin this build discovered, whatever became of it. A "
       "plugin that is not running keeps its entry with the reason in "
       "'status', so this answers \"why is X not available\" as well as \"what "
       "does this build have\".",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) -> Json {
         Json plugins = Json::array();
         for (const PhPluginInfo &info : pluginServer()->plugins())
           plugins.push_back({{"id", info.id},
                              {"name", info.name},
                              {"version", info.version},
                              {"category", info.category},
                              {"state", pluginStateName(info.state)},
                              {"status", info.statusMessage},
                              {"description", info.description}});
         return plugins;
       },
       true});

  add({"plugin_describe",
       "Everything known about one plugin: its dependencies, its licences, "
       "where its bundle is, and the reflected types it registered. The type "
       "list is derived from the registry as the plugin loaded, so it is what "
       "the plugin really provides -- use it to work out which plugin a scene "
       "needs.",
       [] {
         return Json{{"type", "object"},
                     {"properties", {{"id", {{"type", "string"}}}}},
                     {"required", Json::array({"id"})}};
       }(),
       [](const Json &args) -> Json {
         const auto id = args.value("id", std::string{});
         const PhPluginInfo *info = pluginServer()->pluginInfo(id);
         if (!info)
           throw std::runtime_error("no such plugin: " + id);

         Json licenses = Json::array();
         for (const auto &license : info->licenses)
           licenses.push_back({{"name", license.name},
                               {"spdx", license.spdx},
                               {"file", license.file}});

         return Json{{"id", info->id},
                     {"name", info->name},
                     {"version", info->version},
                     {"author", info->author},
                     {"description", info->description},
                     {"category", info->category},
                     {"state", pluginStateName(info->state)},
                     {"status", info->statusMessage},
                     {"bundleDir", info->bundleDir},
                     {"depends", info->depends},
                     {"licenses", licenses},
                     {"providedTypes", info->providedTypes}};
       },
       true});
}

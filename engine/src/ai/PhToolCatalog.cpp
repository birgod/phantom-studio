#include "PhToolCatalog.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhReflectionRpc.hpp"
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

PhToolCatalog::Json PhToolCatalog::listJson() const {
  Json list = Json::array();
  for (const auto &[name, tool] : _impl->tools) {
    list.push_back(
        {{"name", tool.name},
         {"description", tool.description},
         {"inputSchema", tool.inputSchema.is_null() ? Json{{"type", "object"}}
                                                    : tool.inputSchema}});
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
PhToolCatalog::Json reflect(const std::function<PhToolCatalog::Json()> &fn) {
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

} // namespace

void PhToolCatalog::installReflectionTools() {
  add({"engine_list_types", "List all reflected engine type names.",
       Json{{"type", "object"}, {"properties", Json::object()}},
       [](const Json &) {
         return reflect([] { return PhReflectionRpc::listTypes(); });
       }});

  add({"engine_describe_type",
       "Describe a reflected type: its methods and properties.",
       objectSchema({"type"}), [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::describe(args); });
       }});

  add({"object_get", "Get a property value from a live object addressed by id.",
       objectSchema({"object", "property"}), [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::getProperty(args); });
       }});

  add({"object_set", "Set a property on a live object addressed by id.",
       [] {
         Json schema = objectSchema({"object", "property"});
         schema["properties"]["value"] = Json::object();
         schema["required"].push_back("value");
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::setProperty(args); });
       }});

  add({"object_call",
       "Invoke a reflected method on a live object (by id) or static method on "
       "a type. Params: { object|type, method, args:[] }.",
       [] {
         Json schema = objectSchema({"method"});
         schema["properties"]["object"] = {{"type", "string"}};
         schema["properties"]["type"] = {{"type", "string"}};
         schema["properties"]["args"] = {{"type", "array"}};
         return schema;
       }(),
       [](const Json &args) {
         return reflect([&] { return PhReflectionRpc::callMethod(args); });
       }});
}

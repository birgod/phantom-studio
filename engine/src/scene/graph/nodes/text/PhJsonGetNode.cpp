#include "scene/graph/nodes/text/PhJsonGetNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <charconv>

#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::json;

// "a.b[2].c" -> a, b, 2, c. Empty when the path is malformed.
std::optional<std::vector<std::string>> stepsOf(std::string_view path) {
  if (path.starts_with('$'))
    path.remove_prefix(1);
  std::vector<std::string> steps;
  std::string current;
  for (size_t i = 0; i < path.size(); ++i) {
    const char c = path[i];
    if (c == '.') {
      if (!current.empty())
        steps.push_back(std::move(current));
      current.clear();
    } else if (c == '[') {
      const size_t close = path.find(']', i);
      if (close == std::string_view::npos)
        return std::nullopt;
      if (!current.empty())
        steps.push_back(std::move(current));
      current.clear();
      steps.emplace_back(path.substr(i + 1, close - i - 1));
      i = close;
    } else {
      current += c;
    }
  }
  if (!current.empty())
    steps.push_back(std::move(current));
  return steps;
}

const Json *stepInto(const Json &node, const std::string &step) {
  if (node.is_object()) {
    const auto found = node.find(step);
    return found == node.end() ? nullptr : &*found;
  }
  if (node.is_array()) {
    size_t index = 0;
    const auto [end, error] =
        std::from_chars(step.data(), step.data() + step.size(), index);
    if (error != std::errc() || end != step.data() + step.size() ||
        index >= node.size())
      return nullptr;
    return &node[index];
  }
  return nullptr;
}

} // namespace

std::optional<PhVariant> phJsonGet(const std::string &json,
                                   const std::string &path) {
  const Json document = Json::parse(json, nullptr, false);
  if (document.is_discarded())
    return std::nullopt;
  const auto steps = stepsOf(path);
  if (!steps)
    return std::nullopt;
  const Json *node = &document;
  for (const auto &step : *steps)
    if (!(node = stepInto(*node, step)))
      return std::nullopt;
  switch (node->type()) {
  case Json::value_t::null:
    return PhVariant();
  case Json::value_t::boolean:
    return PhVariant(node->get<bool>());
  case Json::value_t::number_integer:
  case Json::value_t::number_unsigned:
    return PhVariant(node->get<int64_t>());
  case Json::value_t::number_float:
    return PhVariant(node->get<double>());
  case Json::value_t::string:
    return PhVariant(node->get<std::string>());
  default:
    return PhVariant(node->dump());
  }
}

struct PhJsonGetNode::Impl {
  std::string path;
};

PhJsonGetNode::PhJsonGetNode() : _impl(std::make_unique<Impl>()) {
  setName("JSON Get");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("json", "string");
  addOutput("value", "any");
  addOutput("found", "bool");
}

PhJsonGetNode::~PhJsonGetNode() = default;

const std::string &PhJsonGetNode::path() const { return _impl->path; }
void PhJsonGetNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

void PhJsonGetNode::process() {
  const PhVariant json = findInput("json")->value();
  const auto value =
      json.isValid() ? phJsonGet(json.toString(), _impl->path) : std::nullopt;
  findOutput("value")->setValue(value.value_or(PhVariant()));
  findOutput("found")->setValue(PhVariant(value.has_value()));
}

PH_REGISTRATION {
  PhType<PhJsonGetNode>("JsonGetNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Text")
      .type_meta("label", std::string("JSON Get"))
      .type_meta(PhMeta::Description,
                 "One value out of JSON text by a path, such as rows[0].zone: "
                 "a SQL Query's rows, an HTTP reply, an agent's answer. An "
                 "object or array comes out as its JSON text.")
      .property(
          "path", [](const PhJsonGetNode &n) { return n.path(); },
          [](PhJsonGetNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Description,
            "Keys between dots, an element as [n]: rows[0].zone. Empty is "
            "the whole value.");
}

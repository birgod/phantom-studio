#include "scene/graph/nodes/text/PhJsonGetNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"

struct PhJsonGetNode::Impl {
  std::string path;
};

PhJsonGetNode::PhJsonGetNode() : _impl(std::make_unique<Impl>()) {
  setName("JSON Get");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("json", "json");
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
  PhVariant json = findInput("json")->value();
  if (json.isString())
    json = phValueFromJson(json.toString()).value_or(PhVariant());
  const auto value = phValueAt(json, _impl->path);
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
                 "One value out of a json value or JSON text by a path, such "
                 "as rows[0].zone: a SQL Query's rows, an HTTP reply, an "
                 "agent's answer.")
      .property(
          "path", [](const PhJsonGetNode &n) { return n.path(); },
          [](PhJsonGetNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Description,
            "Keys between dots, an element as [n]: rows[0].zone. Empty is "
            "the whole value.");
}

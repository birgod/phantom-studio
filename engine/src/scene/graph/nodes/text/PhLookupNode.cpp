#include "scene/graph/nodes/text/PhLookupNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhLookupNode::Impl {
  std::map<std::string, std::string> table;
  std::string fallback;
};

PhLookupNode::PhLookupNode() : _impl(std::make_unique<Impl>()) {
  setName("Lookup");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("key", "string");
  addOutput("value", "string");
  addOutput("matched", "bool");
  addExecOutput("found");
  addExecOutput("notFound");
}

PhLookupNode::~PhLookupNode() = default;

std::map<std::string, std::string> PhLookupNode::table() const {
  return _impl->table;
}
void PhLookupNode::setTable(const std::map<std::string, std::string> &table) {
  if (_impl->table == table)
    return;
  _impl->table = table;
  notifyPropertyChanged("table");
}

const std::string &PhLookupNode::fallback() const { return _impl->fallback; }
void PhLookupNode::setFallback(const std::string &fallback) {
  if (_impl->fallback == fallback)
    return;
  _impl->fallback = fallback;
  notifyPropertyChanged("fallback");
}

void PhLookupNode::process() {
  auto ins = getInputs();
  const PhVariant key = ins.size() > 1 ? ins[1]->value() : PhVariant();
  const auto hit =
      key.isString() ? _impl->table.find(key.toString()) : _impl->table.end();
  const bool matched = hit != _impl->table.end();

  // Values first, so whatever the pulse reaches reads this lookup's answer.
  if (auto *value = findOutput("value"))
    value->setValue(PhVariant(matched ? hit->second : _impl->fallback));
  if (auto *out = findOutput("matched"))
    out->setValue(PhVariant(matched));
  trigger(matched ? "found" : "notFound");
}

PH_REGISTRATION {
  PhType<PhLookupNode>("LookupNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Text")
      .property(
          "table", [](const PhLookupNode &n) { return n.table(); },
          [](PhLookupNode &n, const std::map<std::string, std::string> &v) {
            n.setTable(v);
          })
      .meta(PhMeta::Description,
            "Keys and the value each one gives, one row per key.")
      .property(
          "fallback", [](const PhLookupNode &n) { return n.fallback(); },
          [](PhLookupNode &n, const std::string &v) { n.setFallback(v); })
      .meta(PhMeta::Description, "The value when the key is not in the table.");
}

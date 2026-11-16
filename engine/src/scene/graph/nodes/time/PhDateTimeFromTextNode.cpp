#include "scene/graph/nodes/time/PhDateTimeFromTextNode.hpp"

#include "core/PhDateTime.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>

struct PhDateTimeFromTextNode::Impl {
  std::string text = "1970-01-01T00:00:00";
};

PhDateTimeFromTextNode::PhDateTimeFromTextNode()
    : _impl(std::make_unique<Impl>()) {
  setName("DateTime From Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("datetime", "datetime");
  addOutput("unix", "number");
}

PhDateTimeFromTextNode::~PhDateTimeFromTextNode() = default;

const std::string &PhDateTimeFromTextNode::text() const { return _impl->text; }
void PhDateTimeFromTextNode::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  notifyPropertyChanged("text");
}

void PhDateTimeFromTextNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();

  // A connected input string overrides the stored text; otherwise parse the
  // serialized property.
  std::string source = _impl->text;
  if (!ins.empty() && ins.front()->value().isString())
    source = ins.front()->value().toString();

  auto dt = std::make_shared<PhDateTime>(PhDateTime::fromString(source));
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(dt));
  if (outs.size() > 1)
    outs[1]->setValue(static_cast<double>(dt->toUnixSeconds()));
}

PH_REGISTRATION {
  PhType<PhDateTimeFromTextNode>("DateTimeFromTextNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .property(
          "text", [](const PhDateTimeFromTextNode &n) { return n.text(); },
          [](PhDateTimeFromTextNode &n, const std::string &v) {
            n.setText(v);
          });
}

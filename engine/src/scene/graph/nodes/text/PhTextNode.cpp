#include "scene/graph/nodes/text/PhTextNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhTextNode::Impl {
  std::string text;
};

PhTextNode::PhTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("out", "string");
}

PhTextNode::~PhTextNode() = default;

const std::string &PhTextNode::text() const { return _impl->text; }
void PhTextNode::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  notifyPropertyChanged("text");
}

void PhTextNode::process() {
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(PhVariant(_impl->text));
}

PH_REGISTRATION {
  PhType<PhTextNode>("TextNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Text")
      .property(
          "text", [](const PhTextNode &n) { return n.text(); },
          [](PhTextNode &n, const std::string &v) { n.setText(v); })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "The text it puts out, over as many lines as it needs (edit a "
            "long one in the Properties panel).");
}

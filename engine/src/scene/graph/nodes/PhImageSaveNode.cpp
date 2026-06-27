#include "PhImageSaveNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"

struct PhImageSaveNode::Impl {
  std::string path;
  std::string lastTrigger;
  bool hasTrigger = false;
};

PhImageSaveNode::PhImageSaveNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Save");
  addInput("image", "image");
  addInput("trigger", "any");
  addOutput("success", "bool");
}

PhImageSaveNode::~PhImageSaveNode() = default;

const std::string &PhImageSaveNode::path() const { return _impl->path; }
void PhImageSaveNode::setPath(const std::string &path) {
  if (_impl->path == path)
    return;
  _impl->path = path;
  notifyPropertyChanged("path");
}

void PhImageSaveNode::onStart() {
  _impl->hasTrigger = false;
  _impl->lastTrigger.clear();
}

void PhImageSaveNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();

  // Fire on a change of the trigger input (skipping the initial empty value).
  bool fire = false;
  if (ins.size() > 1) {
    const PhVariant &trig = ins[1]->value();
    if (trig.isValid()) {
      const std::string t = trig.toString();
      if (!_impl->hasTrigger || t != _impl->lastTrigger) {
        fire = _impl->hasTrigger || !t.empty();
        _impl->lastTrigger = t;
        _impl->hasTrigger = true;
      }
    }
  }

  bool success = false;
  if (fire && !_impl->path.empty()) {
    if (auto img = ins[0]->value().getAs<PhImage>())
      success = img->save(_impl->path.c_str());
  }
  if (!outs.empty())
    outs[0]->setValue(PhVariant(success));
}

PH_REGISTRATION {
  PhType<PhImageSaveNode>("PhImageSaveNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Image")
      .property(
          "path", [](const PhImageSaveNode &n) { return n.path(); },
          [](PhImageSaveNode &n, const std::string &v) { n.setPath(v); })
      .property_meta("widget", "path")
      .property_meta("pathMode", "save")
      .property_meta("pathFilter", "Images (*.png *.jpg *.jpeg)");
}

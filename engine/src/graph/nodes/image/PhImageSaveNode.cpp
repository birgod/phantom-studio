#include "graph/nodes/image/PhImageSaveNode.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <cstdint>

struct PhImageSaveNode::Impl {
  std::string path;
  bool success = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhImageSaveNode::PhImageSaveNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Save");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("image", "image");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhImageSaveNode::~PhImageSaveNode() = default;

const std::string &PhImageSaveNode::path() const { return _impl->path; }
void PhImageSaveNode::setPath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = shortened;
  notifyPropertyChanged("path");
}

void PhImageSaveNode::onStart() { _impl->success = false; }

void PhImageSaveNode::process() {
  auto ins = inputs();
  auto outs = outputs();

  _impl->success = false;
  if (!_impl->path.empty() && ins.size() > 1) {
    if (auto img = ins[1]->value().getAs<PhImage>())
      _impl->success = PhWriteImage(_impl->path, *img);
  }
  if (!_impl->success)
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;

  if (!outs.empty())
    outs[0]->setValue(PhVariant(_impl->success));
  if (outs.size() > 1 && _impl->donePulse > 0)
    outs[1]->setValue(_impl->donePulse);
  if (outs.size() > 2 && _impl->failedPulse > 0)
    outs[2]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhImageSaveNode>("ImageSaveNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property(
          "path", [](const PhImageSaveNode &n) { return n.path(); },
          [](PhImageSaveNode &n, const std::string &v) { n.setPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Images (*.png *.jpg *.jpeg)");
}

#include "PhWebCamImageNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhWebCamTextureResource.hpp"

struct PhWebCamImageNode::Impl {
  PhResourceRef<PhWebCamTextureResource> camera;
  std::shared_ptr<PhImage> lastFrame;
};

PhWebCamImageNode::PhWebCamImageNode() : _impl(std::make_unique<Impl>()) {
  setName("WebCam Image");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("image", "image");
  addOutput("capturing", "bool");
}

PhWebCamImageNode::~PhWebCamImageNode() = default;

PhSharedRef<PhWebCamTextureResource> PhWebCamImageNode::camera() const {
  return _impl->camera.shared();
}

void PhWebCamImageNode::setCamera(PhSharedRef<PhWebCamTextureResource> camera) {
  if (_impl->camera.shared() == camera.shared())
    return;
  _impl->camera.set(camera.shared());
  _impl->lastFrame.reset();
  notifyPropertyChanged("camera");
}

void PhWebCamImageNode::onLoad() { _impl->camera.setActive(true); }
void PhWebCamImageNode::onUnload() { _impl->camera.setActive(false); }

void PhWebCamImageNode::process() {
  auto outs = getOutputs();
  bool capturing = false;
  if (auto *cam = _impl->camera.get()) {
    capturing = cam->isCapturing();
    if (auto frame = cam->acquireFrame())
      _impl->lastFrame = std::move(frame);
  }

  if (!outs.empty())
    outs[0]->setValue(_impl->lastFrame ? PhVariant(_impl->lastFrame)
                                       : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(capturing));
}

PH_REGISTRATION {
  PhType<PhWebCamImageNode>("PhWebCamImageNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Image")
      .property("camera", &PhWebCamImageNode::camera,
                &PhWebCamImageNode::setCamera);
}

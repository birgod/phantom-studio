#include "PhWebCamImageNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhWebCamResource.hpp"

struct PhWebCamImageNode::Impl {
  PhResourceRef<PhWebCamResource> webcam;
  std::shared_ptr<const PhImage> lastFrame;
};

PhWebCamImageNode::PhWebCamImageNode() : _impl(std::make_unique<Impl>()) {
  setName("WebCam Image");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("image", "image");
  addOutput("capturing", "bool");
}

PhWebCamImageNode::~PhWebCamImageNode() = default;

PhSharedRef<PhWebCamResource> PhWebCamImageNode::webcam() const {
  return _impl->webcam.shared();
}

void PhWebCamImageNode::setWebcam(PhSharedRef<PhWebCamResource> webcam) {
  if (_impl->webcam.shared() == webcam.shared())
    return;
  _impl->webcam.set(webcam.shared());
  _impl->lastFrame.reset();
  notifyPropertyChanged("webcam");
}

void PhWebCamImageNode::onLoad() { _impl->webcam.setActive(true); }
void PhWebCamImageNode::onUnload() { _impl->webcam.setActive(false); }

void PhWebCamImageNode::process() {
  auto outs = getOutputs();
  bool capturing = false;
  if (auto *webcam = _impl->webcam.get()) {
    capturing = webcam->isCapturing();
    // The frame is pooled and shared; the graph's image port holds a plain
    // image, so what is kept here is the frame's own view of its pixels.
    const PhVideoFrame frame = webcam->acquireFrame();
    if (frame.isValid() && frame.image)
      _impl->lastFrame = frame.image;
  }

  if (!outs.empty())
    // PhVariant cannot hold a const shared_ptr (it erases the type through
    // void), so the const stops here -- see PhTextureSourceNode.
    outs[0]->setValue(_impl->lastFrame
                          ? PhVariant(std::const_pointer_cast<PhImage>(
                                _impl->lastFrame))
                          : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(capturing));
}

PH_REGISTRATION {
  PhType<PhWebCamImageNode>("WebCamImageNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("webcam", &PhWebCamImageNode::webcam,
                &PhWebCamImageNode::setWebcam);
}

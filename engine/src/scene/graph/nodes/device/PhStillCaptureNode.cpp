#include "PhStillCaptureNode.hpp"
#include "PhDeviceResource.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhStillCamera.hpp"

struct PhStillCaptureNode::Impl {
  PhResourceClaim<PhDeviceResource> device;

  // Exec pins are read by revision: a pulse is an arrival, not a value.
  uint64_t captureSeen = 0;
  uint64_t focusSeen = 0;

  // Snapshot for the worker.
  std::shared_ptr<PhStillCameraAccess> jobAccess;
  bool jobFocus = false;

  // The worker's result, read once in publishResult.
  PhStillCaptureResult result;

  // What the pins show.
  std::shared_ptr<const PhImage> image;
  std::string path;
  std::string error;
};

PhStillCaptureNode::PhStillCaptureNode() : _impl(std::make_unique<Impl>()) {
  setName("Still Capture");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("capture");
  addExecInput("autofocus");
  addOutput("image", "image");
  addOutput("path", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhStillCaptureNode::~PhStillCaptureNode() = default;

PhSharedRef<PhDeviceResource> PhStillCaptureNode::device() const {
  return _impl->device.shared();
}

void PhStillCaptureNode::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

// A pulse that arrived during a job is still waiting when the job ends, and
// nothing else would bring this node back to look at it.
bool PhStillCaptureNode::needsGraphTick() const {
  if (PhAsyncGraphNode::needsGraphTick())
    return true;
  auto ins = getInputs();
  return ins[0]->revision() != _impl->captureSeen ||
         ins[1]->revision() != _impl->focusSeen;
}

void PhStillCaptureNode::onLoad() {
  PhAsyncGraphNode::onLoad();
  _impl->device.setActive(true);
}

void PhStillCaptureNode::onUnload() {
  _impl->device.setActive(false);
  PhAsyncGraphNode::onUnload();
}

void PhStillCaptureNode::onAsyncReset() {
  auto ins = getInputs();
  _impl->captureSeen = ins[0]->revision();
  _impl->focusSeen = ins[1]->revision();
  _impl->image = nullptr;
  _impl->path.clear();
  _impl->error.clear();
}

bool PhStillCaptureNode::prepareJob() {
  auto ins = getInputs();
  const bool capture = ins[0]->revision() != _impl->captureSeen;
  const bool focus = ins[1]->revision() != _impl->focusSeen;
  if (!capture && !focus)
    return false;

  // Focus goes first: both pulses in one step mean "focus, then shoot".
  _impl->jobFocus = focus;
  if (focus)
    _impl->focusSeen = ins[1]->revision();
  else
    _impl->captureSeen = ins[0]->revision();

  auto *device = _impl->device.get();
  _impl->jobAccess =
      device ? device->findService<PhStillCameraAccess>() : nullptr;
  if (!_impl->jobAccess) {
    // The pulse is used up, so it has to be answered: silence would read as
    // "still exposing".
    _impl->error = device ? "This device is not a still camera"
                          : "No camera: choose a still camera device asset";
    trigger("failed");
    return false;
  }
  return true;
}

void PhStillCaptureNode::runJob() {
  _impl->result = {};
  if (_impl->jobFocus)
    _impl->result.ok = _impl->jobAccess->autofocus(_impl->result.error);
  else
    _impl->result = _impl->jobAccess->capture();
}

void PhStillCaptureNode::publishResult() {
  PhStillCaptureResult result = std::move(_impl->result);
  _impl->jobAccess = nullptr;
  _impl->error = result.error;
  if (result.ok && !_impl->jobFocus) {
    _impl->image = std::move(result.image);
    _impl->path = result.paths.empty() ? std::string() : result.paths.front();
  }
  onProcessTick();
  trigger(result.ok ? "done" : "failed");
}

void PhStillCaptureNode::onProcessTick() {
  auto outs = getOutputs();
  outs[0]->setValue(
      _impl->image ? PhVariant(std::const_pointer_cast<PhImage>(_impl->image))
                   : PhVariant());
  outs[1]->setValue(PhVariant(_impl->path));
  outs[2]->setValue(PhVariant(_impl->error));
}

PH_REGISTRATION {
  PhType<PhStillCaptureNode>("StillCaptureNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .property("device", &PhStillCaptureNode::device,
                &PhStillCaptureNode::setDevice)
      .meta(PhMeta::Description, "The camera: a still camera device asset.");
}

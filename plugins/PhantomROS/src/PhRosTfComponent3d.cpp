#include "PhRosTfComponent3d.hpp"
#include "PhRosBackend.hpp"
#include "PhRosRuntime.hpp"
#include <PhNode3d.hpp>
#include <PhQuaternion.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <mutex>

namespace {

// Scene axes from ROS's: scene x (right) is ROS -y (left), scene y (up) ROS
// z, scene z (forward) ROS x. A mirror -- the two disagree on handedness --
// so it is applied on both sides of a pose rather than to it alone, which
// leaves a proper rotation.
PhMatrix4f sceneFromRos() {
  PhMatrix4f m = PhMatrix4f::Zero();
  m(0, 1) = -1.0f;
  m(1, 2) = 1.0f;
  m(2, 0) = 1.0f;
  m(3, 3) = 1.0f;
  return m;
}

std::string frameListStr(const std::string &chosen) {
  std::string list = "\t(none)";
  bool listed = chosen.empty();
  if (PhRosBackend *backend = PhRosRuntime::acquire()) {
    auto frames = backend->tfFrames();
    std::ranges::sort(frames);
    for (const std::string &frame : frames) {
      list += "\n" + frame + "\t" + frame;
      listed = listed || frame == chosen;
    }
  }
  if (!listed)
    list += "\n" + chosen + "\t" + chosen + "  (not seen)";
  return list;
}

} // namespace

struct PhRosTfComponent3d::Impl {
  std::string frame;
  std::string referenceFrame = "map";

  mutable std::mutex statusMutex;
  std::string status = "not following yet";

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(statusMutex);
    status = std::move(text);
  }
};

PhRosTfComponent3d::PhRosTfComponent3d() : _impl(std::make_unique<Impl>()) {}

PhRosTfComponent3d::~PhRosTfComponent3d() = default;

const std::string &PhRosTfComponent3d::getFrame() const { return _impl->frame; }
void PhRosTfComponent3d::setFrame(const std::string &frame) {
  if (_impl->frame == frame)
    return;
  _impl->frame = frame;
  notifyPropertyChanged("frame");
}

const std::string &PhRosTfComponent3d::getReferenceFrame() const {
  return _impl->referenceFrame;
}
void PhRosTfComponent3d::setReferenceFrame(const std::string &frame) {
  if (_impl->referenceFrame == frame)
    return;
  _impl->referenceFrame = frame;
  notifyPropertyChanged("referenceFrame");
}

std::string PhRosTfComponent3d::getFrameListStr() const {
  return frameListStr(_impl->frame);
}
std::string PhRosTfComponent3d::getReferenceFrameListStr() const {
  return frameListStr(_impl->referenceFrame);
}

std::string PhRosTfComponent3d::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->statusMutex);
  return _impl->status;
}

PhMatrix4f PhRosTfComponent3d::rosToScene(const PhMatrix4f &rosPose) {
  const PhMatrix4f axes = sceneFromRos();
  return axes * rosPose * axes.transpose();
}

bool PhRosTfComponent3d::hasLiveContent() const {
  return !_impl->frame.empty() && !_impl->referenceFrame.empty();
}

void PhRosTfComponent3d::onUpdateContent() {
  PhNode3d *node = getNode();
  if (!node || !hasLiveContent())
    return;
  PhRosBackend *backend = PhRosRuntime::acquire();
  if (!backend) {
    _impl->setStatus(PhRosRuntime::status());
    return;
  }
  auto pose = backend->lookupTransform(_impl->referenceFrame, _impl->frame);
  if (!pose) {
    _impl->setStatus(_impl->frame + " is not connected to " +
                     _impl->referenceFrame + " in TF yet");
    return;
  }
  const PhMatrix4f local = rosToScene(*pose);
  const PhVector3f position(local(0, 3), local(1, 3), local(2, 3));
  const PhMatrix3f turn = local.block<3, 3>(0, 0);
  // Set field by field: the transform carries the node's change hook, which
  // assigning a whole one would drop. Unchanged, nothing is marked dirty.
  PhTransformf &transform = node->transform();
  if (!transform.position().isApprox(position, 1e-6f))
    transform.setPosition(position);
  const PhQuaternionf rotation(turn);
  if (!transform.rotation().isApprox(rotation, 1e-6f))
    transform.setRotation(rotation);
  _impl->setStatus("following " + _impl->frame + " in " +
                   _impl->referenceFrame);
}

PH_REGISTRATION {
  using C = PhRosTfComponent3d;
  PhType<C>("RosTfComponent3d")
      .module("ROS")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::Category, "ROS")
      .type_meta(PhMeta::Unique, true)
      .method("getFrameListStr", &C::getFrameListStr)
      .method("getReferenceFrameListStr", &C::getReferenceFrameListStr)
      .property(
          "frame", [](const C &c) { return c.getFrame(); },
          [](C &c, const std::string &v) { c.setFrame(v); })
      .meta("options_method", "getFrameListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The TF frame the node follows: \"base_link\" for a robot.")
      .property(
          "referenceFrame", [](const C &c) { return c.getReferenceFrame(); },
          [](C &c, const std::string &v) { c.setReferenceFrame(v); })
      .meta("options_method", "getReferenceFrameListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "What the frame's pose is relative to (\"map\", \"odom\", "
            "\"world\"): the node's parent stands for it.")
      .readonly_property("status", &C::getStatus)
      .meta(PhMeta::Transient, true);
}

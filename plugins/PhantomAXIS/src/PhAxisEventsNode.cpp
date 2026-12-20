#include "PhAxisEventsNode.hpp"

#include <core/PhObjectMeta.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include <serialization/PhArchive.hpp>
#include "PhAxisCameraResource.hpp"
#include "PhAxisEvents.hpp"
#include "PhAxisSettings.hpp"

namespace {

// What most want watched: someone covering or turning the camera, and its
// digital input.
constexpr const char *kDefaultTopics = "tns1:VideoSource/tnsaxis:Tampering\n"
                                       "tns1:Device/tnsaxis:IO/Port";

std::string jsonOf(const PhAxisEventItems &items) {
  PhArchive object = PhArchive::object();
  for (const auto &[name, value] : items)
    object[name] = value;
  return object.toJson();
}

} // namespace

struct PhAxisEventsNode::Impl {
  PhRef<PhAxisCameraResource> camera;
  std::string topics = kDefaultTopics;
  PhAxisEventStream stream;
};

PhAxisEventsNode::PhAxisEventsNode() : _impl(std::make_unique<Impl>()) {
  setName("AXIS Events");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("topic", "string");
  addOutput("source", "string");
  addOutput("data", "string");
  addOutput("value", "string");
  addOutput("active", "bool");
  addOutput("time", "number");
  addOutput("connected", "bool");
  addOutput("error", "string");
  addExecOutput("event");
}

PhAxisEventsNode::~PhAxisEventsNode() = default;

PhRef<PhAxisCameraResource> PhAxisEventsNode::camera() const {
  return _impl->camera.shared();
}
void PhAxisEventsNode::setCamera(PhRef<PhAxisCameraResource> camera) {
  if (_impl->camera.shared() == camera.shared())
    return;
  _impl->camera = camera.shared();
  notifyPropertyChanged("camera");
}

const std::string &PhAxisEventsNode::topics() const { return _impl->topics; }
void PhAxisEventsNode::setTopics(const std::string &topics) {
  if (_impl->topics == topics)
    return;
  _impl->topics = topics;
  notifyPropertyChanged("topics");
}

void PhAxisEventsNode::onStart() {
  _impl->stream.stop();
  findOutput("connected")->setValue(false);
  findOutput("error")->setValue(std::string());
}

void PhAxisEventsNode::onStop() { _impl->stream.stop(); }

void PhAxisEventsNode::process() {
  Impl &impl = *_impl;
  PhAxisCameraResource *camera = impl.camera.get();
  if (!camera) {
    impl.stream.stop();
    findOutput("connected")->setValue(false);
    findOutput("error")->setValue(
        std::string("Choose the AXIS camera asset whose events to receive."));
    return;
  }

  // The subscription follows the asset and the topics: an edit to either
  // subscribes again.
  PhAxisEventStream::Target target;
  target.host = camera->host();
  target.port = camera->port();
  target.user = camera->user();
  target.password = phAxisPassword(target.user, target.host);
  target.topics = impl.topics;
  if (!impl.stream.running() || !(impl.stream.target() == target))
    impl.stream.start(target);

  findOutput("connected")->setValue(impl.stream.connected());
  findOutput("error")->setValue(impl.stream.problem());

  const auto event = impl.stream.next();
  if (!event)
    return;
  const std::string value =
      event->data.empty() ? std::string() : event->data.front().second;
  findOutput("topic")->setValue(event->topic);
  findOutput("source")->setValue(jsonOf(event->source));
  findOutput("data")->setValue(jsonOf(event->data));
  findOutput("value")->setValue(value);
  findOutput("active")->setValue(value == "1" || value == "true");
  findOutput("time")->setValue(static_cast<double>(event->timestamp));
  trigger("event");
}

PH_REGISTRATION {
  PhType<PhAxisEventsNode>("AxisEventsNode")
      .module("AXIS")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::LiveOnly)
      .type_meta(PhMeta::Label, "AXIS Events")
      .type_meta(PhMeta::Description,
                 "An AXIS camera's events as they happen (tampering, a "
                 "digital input, day and night, an application's alarm), "
                 "one a step, oldest first.")
      .property("camera", &PhAxisEventsNode::camera,
                &PhAxisEventsNode::setCamera)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "The AXIS camera asset: its address, user and password. Its "
            "picture is not opened for this.")
      .property("topics", &PhAxisEventsNode::topics,
                &PhAxisEventsNode::setTopics)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "The events to receive, one topic filter a line: "
            "tns1:VideoSource/tnsaxis:Tampering (covered or turned), "
            "tns1:Device/tnsaxis:IO/Port (digital input), "
            "tns1:VideoSource/tnsaxis:DayNightVision, "
            "tns1:VideoSource/tnsaxis:Autofocus. \"//.\" at the end takes "
            "a whole subtree (tns1:VideoSource//.).");
}

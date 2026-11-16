#include "PhRosTopicNodes.hpp"

#include <core/PhFrameStamp.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhRosLink.hpp"
#include "PhRosRuntime.hpp"
#include "PhRosValues.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <optional>

namespace {

using Clock = std::chrono::steady_clock;
// How long a node that could not reach its topic waits before trying again.
constexpr auto kRetryInterval = std::chrono::seconds(1);

// The field pins a node should have: one per path listed, whatever pins of
// its own it has besides. A path that stays keeps its pin, and what it is
// wired to.
void syncFieldPins(PhGraphNode &node, const std::vector<std::string> &fields,
                   bool inputs, const std::vector<std::string> &fixed) {
  std::vector<std::string> wanted;
  for (const auto &field : fields)
    if (!field.empty() && std::ranges::find(fixed, field) == fixed.end() &&
        std::ranges::find(wanted, field) == wanted.end())
      wanted.push_back(field);
  for (auto *port : inputs ? node.getInputs() : node.getOutputs()) {
    const std::string &name = port->getName();
    if (std::ranges::find(fixed, name) == fixed.end() &&
        std::ranges::find(wanted, name) == wanted.end())
      node.removePort(port);
  }
  for (const auto &name : wanted)
    if (!(inputs ? node.findInput(name) : node.findOutput(name))) {
      if (inputs)
        node.addInput(name, "any");
      else
        node.addOutput(name, "any");
    }
}

// The topic dropdown (options_method): every topic the graph carries, with
// its type; the chosen one stays listed when it is not seen.
std::string topicListStr(const std::string &chosen) {
  std::string list = "\t(none)";
  bool listed = chosen.empty();
  if (PhRosBackend *backend = PhRosRuntime::acquire())
    for (const PhRosTopic &topic : backend->topics()) {
      std::string types;
      for (const auto &type : topic.types)
        types += (types.empty() ? "" : ", ") + type;
      list += "\n" + topic.name + "\t" + topic.name + "  (" + types + ")";
      listed = listed || topic.name == chosen;
    }
  if (!listed)
    list += "\n" + chosen + "\t" + chosen + "  (not seen)";
  return list;
}

// The type dropdown: empty for "what the graph says", the topic's own types,
// then every installed one.
std::string typeListStr(const std::string &topic, const std::string &chosen) {
  std::string list = "\t(from the graph)";
  std::vector<std::string> listed;
  if (PhRosBackend *backend = PhRosRuntime::acquire()) {
    for (const PhRosTopic &seen : backend->topics())
      if (seen.name == topic || seen.name == "/" + topic)
        for (const auto &type : seen.types) {
          list += "\n" + type + "\t" + type + "  (on " + seen.name + ")";
          listed.push_back(type);
        }
    for (const auto &type : backend->messageTypes())
      if (std::ranges::find(listed, type) == listed.end()) {
        list += "\n" + type + "\t" + type;
        listed.push_back(type);
      }
  }
  if (!chosen.empty() && std::ranges::find(listed, chosen) == listed.end())
    list += "\n" + chosen + "\t" + chosen + "  (not installed)";
  return list;
}

} // namespace

// ── Subscribe ──────────────────────────────────────────────────────────────

namespace {

const std::vector<std::string> kSubscribeOutputs = {"message", "timestamp",
                                                    "received"};

// What the subscription's callback leaves for the graph: shared, so it can
// outlive the node by the one message already on its way.
struct Inbox {
  std::mutex mutex;
  std::optional<PhRosValue> latest;
  uint64_t count = 0;
  int64_t hostTimeNs = 0;
};

} // namespace

struct PhRosSubscribeNode::Impl {
  std::string topic;
  std::string type;
  std::vector<std::string> fields;

  std::shared_ptr<PhRosLink> link = PhRosLink::make();
  std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
  uint64_t taken = 0;
  bool loaded = false;
  Clock::time_point nextAttempt;

  mutable std::mutex statusMutex;
  std::string status = "not loaded";

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(statusMutex);
    status = std::move(text);
  }

  // Settings changed: the next step subscribes afresh.
  void reset() {
    link->release();
    nextAttempt = {};
  }

  void subscribe() {
    if (topic.empty()) {
      setStatus("no topic");
      return;
    }
    if (Clock::now() < nextAttempt)
      return;
    nextAttempt = Clock::now() + kRetryInterval;
    PhRosBackend *backend = PhRosRuntime::acquire();
    if (!backend) {
      setStatus(PhRosRuntime::status());
      return;
    }
    std::string error;
    auto handle = backend->subscribeMessage(
        topic, type,
        [inbox = inbox](PhRosValue value) {
          std::lock_guard<std::mutex> lock(inbox->mutex);
          inbox->latest = std::move(value);
          ++inbox->count;
          inbox->hostTimeNs = PhFrameStamp::now();
        },
        error);
    if (!handle) {
      setStatus(error);
      return;
    }
    {
      std::lock_guard<std::mutex> lock(link->mutex);
      link->handle = std::move(handle);
    }
    setStatus("subscribed to " + topic);
  }
};

PhRosSubscribeNode::PhRosSubscribeNode() : _impl(std::make_unique<Impl>()) {
  setName("ROS Subscribe");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("message", "string");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhRosSubscribeNode::~PhRosSubscribeNode() { _impl->link->release(); }

const std::string &PhRosSubscribeNode::topic() const { return _impl->topic; }
void PhRosSubscribeNode::setTopic(const std::string &topic) {
  if (_impl->topic == topic)
    return;
  _impl->topic = topic;
  _impl->reset();
  notifyPropertyChanged("topic");
}

const std::string &PhRosSubscribeNode::type() const { return _impl->type; }
void PhRosSubscribeNode::setType(const std::string &type) {
  if (_impl->type == type)
    return;
  _impl->type = type;
  _impl->reset();
  notifyPropertyChanged("type");
}

const std::vector<std::string> &PhRosSubscribeNode::fields() const {
  return _impl->fields;
}
void PhRosSubscribeNode::setFields(const std::vector<std::string> &fields) {
  if (_impl->fields == fields)
    return;
  _impl->fields = fields;
  syncFieldPins(*this, fields, /*inputs=*/false, kSubscribeOutputs);
  notifyPropertyChanged("fields");
}

std::string PhRosSubscribeNode::getTopicListStr() const {
  return topicListStr(_impl->topic);
}
std::string PhRosSubscribeNode::getTypeListStr() const {
  return typeListStr(_impl->topic, _impl->type);
}
std::string PhRosSubscribeNode::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->statusMutex);
  return _impl->status;
}

void PhRosSubscribeNode::onLoad() {
  _impl->loaded = true;
  _impl->nextAttempt = {};
}

void PhRosSubscribeNode::onUnload() {
  _impl->loaded = false;
  _impl->link->release();
  _impl->setStatus("not loaded");
}

void PhRosSubscribeNode::process() {
  bool subscribed;
  {
    std::lock_guard<std::mutex> lock(_impl->link->mutex);
    subscribed = _impl->link->handle != nullptr;
  }
  if (!subscribed)
    _impl->subscribe();

  std::optional<PhRosValue> message;
  int64_t hostTimeNs = 0;
  {
    std::lock_guard<std::mutex> lock(_impl->inbox->mutex);
    if (_impl->inbox->count == _impl->taken)
      return; // the pins keep the last message
    _impl->taken = _impl->inbox->count;
    message = _impl->inbox->latest;
    hostTimeNs = _impl->inbox->hostTimeNs;
  }
  if (!message)
    return;
  findOutput("message")->setValue(PhVariant(PhRosValues::toJson(*message)));
  findOutput("timestamp")
      ->setValue(PhVariant(static_cast<double>(hostTimeNs) * 1e-9));
  for (const auto &path : _impl->fields)
    if (auto *pin = findOutput(path)) {
      const PhRosValue *field = PhRosValues::find(*message, path);
      pin->setValue(field ? PhRosValues::toVariant(*field) : PhVariant());
    }
  trigger("received");
}

// ── Publish ────────────────────────────────────────────────────────────────

namespace {

const std::vector<std::string> kPublishInputs = {"trigger", "message"};

PhRosQos qosOf(const std::string &name) {
  if (name == "sensor")
    return PhRosQos::SensorData;
  if (name == "latched")
    return PhRosQos::Latched;
  return PhRosQos::Default;
}

} // namespace

struct PhRosPublishNode::Impl {
  std::string topic;
  std::string type;
  std::string qos = "default";
  std::vector<std::string> fields;

  std::shared_ptr<PhRosLink> link = PhRosLink::make();

  mutable std::mutex statusMutex;
  std::string status = "not published yet";

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(statusMutex);
    status = std::move(text);
  }

  // The publisher, advertised on first use (and again after the settings or
  // ROS changed). Called with the link's lock held.
  PhRosPublisher *publisher(std::string &error) {
    if (link->handle)
      return static_cast<PhRosPublisher *>(link->handle.get());
    if (topic.empty()) {
      error = "no topic";
      return nullptr;
    }
    PhRosBackend *backend = PhRosRuntime::acquire();
    if (!backend) {
      error = PhRosRuntime::status();
      return nullptr;
    }
    auto advertised = backend->advertise(topic, type, qosOf(qos), error);
    if (!advertised)
      return nullptr;
    link->handle = std::move(advertised);
    return static_cast<PhRosPublisher *>(link->handle.get());
  }
};

PhRosPublishNode::PhRosPublishNode() : _impl(std::make_unique<Impl>()) {
  setName("ROS Publish");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("message", "string");
  addExecOutput("done");
  addExecOutput("failed");
  addOutput("error", "string");
}

PhRosPublishNode::~PhRosPublishNode() { _impl->link->release(); }

const std::string &PhRosPublishNode::topic() const { return _impl->topic; }
void PhRosPublishNode::setTopic(const std::string &topic) {
  if (_impl->topic == topic)
    return;
  _impl->topic = topic;
  _impl->link->release();
  notifyPropertyChanged("topic");
}

const std::string &PhRosPublishNode::type() const { return _impl->type; }
void PhRosPublishNode::setType(const std::string &type) {
  if (_impl->type == type)
    return;
  _impl->type = type;
  _impl->link->release();
  notifyPropertyChanged("type");
}

const std::string &PhRosPublishNode::qos() const { return _impl->qos; }
void PhRosPublishNode::setQos(const std::string &qos) {
  if (_impl->qos == qos)
    return;
  _impl->qos = qos;
  _impl->link->release();
  notifyPropertyChanged("qos");
}

const std::vector<std::string> &PhRosPublishNode::fields() const {
  return _impl->fields;
}
void PhRosPublishNode::setFields(const std::vector<std::string> &fields) {
  if (_impl->fields == fields)
    return;
  _impl->fields = fields;
  syncFieldPins(*this, fields, /*inputs=*/true, kPublishInputs);
  notifyPropertyChanged("fields");
}

std::string PhRosPublishNode::getTopicListStr() const {
  return topicListStr(_impl->topic);
}
std::string PhRosPublishNode::getTypeListStr() const {
  return typeListStr(_impl->topic, _impl->type);
}
std::string PhRosPublishNode::getQosListStr() const {
  return "default\tReliable (commands, state)\n"
         "sensor\tBest effort (a stream of readings)\n"
         "latched\tLatched (kept for late subscribers)";
}

std::string PhRosPublishNode::getMessageTemplate() const {
  PhRosBackend *backend = PhRosRuntime::acquire();
  if (!backend)
    return {};
  std::string type = _impl->type;
  if (type.empty())
    for (const PhRosTopic &topic : backend->topics())
      if ((topic.name == _impl->topic || topic.name == "/" + _impl->topic) &&
          !topic.types.empty())
        type = topic.types.front();
  if (type.empty())
    return {};
  std::string error;
  auto message = backend->defaultMessage(type, error);
  return message ? PhRosValues::toJson(*message, /*pretty=*/true) : error;
}

std::string PhRosPublishNode::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->statusMutex);
  return _impl->status;
}

void PhRosPublishNode::onUnload() { _impl->link->release(); }

void PhRosPublishNode::process() {
  std::string error;
  PhRosValue message = PhRosValue::object();
  // Nothing wired in is a message at its defaults.
  const PhVariant &input = findInput("message")->value();
  const std::string text =
      input.isValid() && !input.isNull() ? input.toString() : std::string();
  bool ok = text.find_first_not_of(" \t\r\n") == std::string::npos ||
            PhRosValues::fromJson(text, message, error);
  for (const auto &path : _impl->fields) {
    if (!ok)
      break;
    if (auto *pin = findInput(path); pin && pin->value().isValid())
      ok = PhRosValues::assign(message, path,
                               PhRosValues::fromVariant(pin->value()), error);
  }
  if (ok) {
    std::lock_guard<std::mutex> lock(_impl->link->mutex);
    PhRosPublisher *publisher = _impl->publisher(error);
    ok = publisher && publisher->publish(message, error);
  }
  findOutput("error")->setValue(PhVariant(ok ? std::string() : error));
  if (ok) {
    _impl->setStatus("published on " + _impl->topic);
    trigger("done");
  } else {
    _impl->setStatus(error);
    trigger("failed");
  }
}

PH_REGISTRATION {
  using S = PhRosSubscribeNode;
  PhType<S>("RosSubscribeNode")
      .module("ROS")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ROS")
      .method("getTopicListStr", &S::getTopicListStr)
      .method("getTypeListStr", &S::getTypeListStr)
      .property(
          "topic", [](const S &n) { return n.topic(); },
          [](S &n, const std::string &v) { n.setTopic(v); })
      .meta("options_method", "getTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "The topic to read: \"/cmd_vel\".")
      .property(
          "type", [](const S &n) { return n.type(); },
          [](S &n, const std::string &v) { n.setType(v); })
      .meta("options_method", "getTypeListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The message type, \"geometry_msgs/msg/Twist\". Empty takes the "
            "type the topic is published in.")
      .property(
          "fields", [](const S &n) { return n.fields(); },
          [](S &n, const std::vector<std::string> &v) { n.setFields(v); })
      .meta(PhMeta::Description,
            "Fields that get pins of their own, by path: \"linear.x\", "
            "\"header.frame_id\", \"position[2]\".")
      .readonly_property("status", &S::getStatus)
      .meta(PhMeta::Transient, true);

  using P = PhRosPublishNode;
  PhType<P>("RosPublishNode")
      .module("ROS")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ROS")
      .method("getTopicListStr", &P::getTopicListStr)
      .method("getTypeListStr", &P::getTypeListStr)
      .method("getQosListStr", &P::getQosListStr)
      .property(
          "topic", [](const P &n) { return n.topic(); },
          [](P &n, const std::string &v) { n.setTopic(v); })
      .meta("options_method", "getTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "The topic to publish on: \"/cmd_vel\".")
      .property(
          "type", [](const P &n) { return n.type(); },
          [](P &n, const std::string &v) { n.setType(v); })
      .meta("options_method", "getTypeListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The message type, \"geometry_msgs/msg/Twist\". Empty takes the "
            "type the topic is already published in.")
      .property(
          "qos", [](const P &n) { return n.qos(); },
          [](P &n, const std::string &v) { n.setQos(v); })
      .meta("options_method", "getQosListStr")
      .property(
          "fields", [](const P &n) { return n.fields(); },
          [](P &n, const std::vector<std::string> &v) { n.setFields(v); })
      .meta(PhMeta::Description,
            "Fields that get input pins of their own, by path: \"linear.x\". "
            "Their values go into the message on top of \"message\".")
      .readonly_property("messageTemplate", &P::getMessageTemplate)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "A message of the type with every field at its default: the "
            "fields there are, and what \"message\" may hold.")
      .readonly_property("status", &P::getStatus)
      .meta(PhMeta::Transient, true);
}

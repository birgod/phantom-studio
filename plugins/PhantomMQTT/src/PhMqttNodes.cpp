#include "PhMqttNodes.hpp"

#include <core/PhCharset.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphRun.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/run/PhGraphDefinition.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMqttConnectionResource.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace {

constexpr const char *kNoConnection =
    "No connection: choose an MQTT Connection asset.";

// By output name: a run's event, shown in its record.
PhVariant eventOf(const PhMqttMessage &message) {
  const std::string text = phValidUtf8(message.payload);
  auto event = std::make_shared<std::map<std::string, PhVariant>>();
  (*event)["topic"] = PhVariant(message.topic);
  (*event)["data"] = phValueFromJson(text).value_or(PhVariant(text));
  (*event)["text"] = PhVariant(text);
  (*event)["retained"] = PhVariant(message.retain);
  return PhVariant(std::move(event));
}

} // namespace

// ── Listening ──────────────────────────────────────────────────────────────

PhMqttSubscribeNode::PhMqttSubscribeNode() {
  setName("MQTT Subscribe");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("topic", "string");
  addOutput("data", "json");
  addOutput("text", "string");
  addOutput("retained", "bool");
  addOutput("waiting", "number");
  addOutput("error", "string");
  addExecOutput("received");
}

PhMqttSubscribeNode::~PhMqttSubscribeNode() = default;

PhRef<PhMqttConnectionResource> PhMqttSubscribeNode::connection() const {
  return _connection;
}
void PhMqttSubscribeNode::setConnection(
    PhRef<PhMqttConnectionResource> connection) {
  if (_connection.shared() == connection.shared())
    return;
  _connection = connection.shared();
  listenAgain();
  notifyPropertyChanged("connection");
}

void PhMqttSubscribeNode::setTopic(const std::string &topic) {
  if (_topic == topic)
    return;
  _topic = topic;
  listenAgain();
  notifyPropertyChanged("topic");
}

void PhMqttSubscribeNode::setQos(int qos) {
  qos = std::clamp(qos, 0, 1);
  if (_qos == qos)
    return;
  _qos = qos;
  listenAgain();
  notifyPropertyChanged("qos");
}

void PhMqttSubscribeNode::setLatest(bool latest) {
  if (_latest == latest)
    return;
  _latest = latest;
  notifyPropertyChanged("latest");
}

void PhMqttSubscribeNode::listen() {
  _arrived.clear();
  // The new one before the old one goes: a topic both want stays subscribed.
  std::unique_ptr<PhMqttListener> next;
  if (const auto connection = _connection.shared();
      connection && !_topic.empty())
    next = connection->listen(_topic, _qos);
  _listener = std::move(next);
}

void PhMqttSubscribeNode::listenAgain() {
  if (_listens)
    listen();
}

void PhMqttSubscribeNode::onStart() {
  PhGraphNode::onStart();
  _listens = triggerRole() != TriggerRole::GivesEvent;
  listenAgain();
}

void PhMqttSubscribeNode::onStop() {
  _listens = false;
  _arrived.clear();
  _listener.reset();
}

void PhMqttSubscribeNode::give(const PhVariant &event) {
  using Values = std::map<std::string, PhVariant>;
  const auto values = event.getAs<Values>();
  for (const char *name : {"topic", "data", "text", "retained"}) {
    const auto value = values ? values->find(name) : Values::const_iterator();
    findOutput(name)->setValue(values && value != values->end() ? value->second
                                                                : PhVariant());
  }
}

void PhMqttSubscribeNode::startRun(const PhVariant &event) {
  give(event);
  trigger("received");
}

void PhMqttSubscribeNode::process() {
  if (_listener)
    for (auto &message : _listener->take())
      _arrived.push_back(std::move(message));

  // Why nothing can come is the node's error too: what is wired to it is what
  // someone looks at.
  std::string error;
  if (const auto connection = _connection.shared()) {
    error = _topic.empty() ? "Give the topic to listen to."
                           : connection->filterError(_topic);
    if (const PhDiagnostic status = connection->status();
        error.empty() && status.severity == PhSeverity::Error)
      error = status.message;
  } else {
    error = kNoConnection;
  }
  findOutput("error")->setValue(PhVariant(error));

  // Each message its own run, all at once; the last one's values stay on the
  // outputs, for the editor to offer as {{ }}.
  const bool startsRuns = triggerRole() == TriggerRole::StartsRuns;
  bool received = false;
  if (startsRuns) {
    for (const auto &message : std::exchange(_arrived, {})) {
      const PhVariant event = eventOf(*message);
      give(event);
      startRunFor(event);
    }
  } else if (!_arrived.empty()) {
    const auto message = _latest ? _arrived.back() : _arrived.front();
    if (_latest)
      _arrived.clear();
    else
      _arrived.pop_front();
    give(eventOf(*message));
    // As it came: it may be bytes, for a node that unpacks them.
    findOutput("text")->setValue(PhVariant(message->payload));
    received = true;
  }
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_arrived.size())));
  if (received)
    trigger("received");
}

// ── Publishing ─────────────────────────────────────────────────────────────

PhMqttPublishNode::PhMqttPublishNode() {
  setName("MQTT Publish");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("publish");
  addInput("payload");
  addInput("topic", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhMqttPublishNode::~PhMqttPublishNode() = default;

PhRef<PhMqttConnectionResource> PhMqttPublishNode::connection() const {
  return _connection;
}
void PhMqttPublishNode::setConnection(
    PhRef<PhMqttConnectionResource> connection) {
  if (_connection.shared() == connection.shared())
    return;
  _connection = connection.shared();
  _told.reset();
  notifyPropertyChanged("connection");
}

void PhMqttPublishNode::setTopic(const std::string &topic) {
  if (_topic == topic)
    return;
  _topic = topic;
  notifyPropertyChanged("topic");
}

void PhMqttPublishNode::setQos(int qos) {
  qos = std::clamp(qos, 0, 1);
  if (_qos == qos)
    return;
  _qos = qos;
  notifyPropertyChanged("qos");
}

void PhMqttPublishNode::setRetain(bool retain) {
  if (_retain == retain)
    return;
  _retain = retain;
  notifyPropertyChanged("retain");
}

void PhMqttPublishNode::setOnChange(bool onChange) {
  if (_onChange == onChange)
    return;
  _onChange = onChange;
  notifyPropertyChanged("onChange");
}

void PhMqttPublishNode::onStart() {
  PhGraphNode::onStart();
  _told.reset();
  _seenPublish = findInput("publish")->revision();
  findOutput("error")->setValue(PhVariant(std::string()));
}

void PhMqttPublishNode::process() {
  const uint64_t pulse = findInput("publish")->revision();
  const bool asked = pulse != _seenPublish;
  _seenPublish = pulse;
  const PhVariant payload = findInput("payload")->value();
  if (!asked && (!_onChange || !payload.isValid()))
    return;

  Told next{_topic, phValueText(payload)};
  if (const PhVariant topic = findInput("topic")->value();
      topic.isString() && !topic.toString().empty())
    next.topic = topic.toString();
  if (!asked && _told == next)
    return;

  const auto connection = _connection.shared();
  const std::string error =
      connection ? connection->send({next.topic, next.payload, _qos, _retain})
                 : std::string(kNoConnection);
  findOutput("error")->setValue(PhVariant(error));
  // A change that is not taken is tried again each step, until it is.
  if (error.empty())
    _told = std::move(next);
  if (error.empty())
    trigger("done");
  else if (asked)
    trigger("failed");
}

PH_REGISTRATION {
  PhType<PhMqttSubscribeNode>("MqttSubscribeNode")
      .module("MQTT")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::StartsRuns)
      .typeMeta(PhMeta::Label, "MQTT Subscribe")
      .typeMeta(PhMeta::Description,
                "Fires for each message that comes for a topic: a sensor's "
                "reading, a switch, another machine. data is its JSON as a "
                "value (read it with JSON Get), or its text. In a OneShot "
                "Graph Scene each message is a run of its own.")
      .property("connection", &PhMqttSubscribeNode::connection,
                &PhMqttSubscribeNode::setConnection)
      .meta(PhMeta::Description, "The MQTT Connection asset to listen on.")
      .property("topic", &PhMqttSubscribeNode::topic,
                &PhMqttSubscribeNode::setTopic)
      .meta(PhMeta::Description,
            "What to listen to: home/hall/light, home/+/light for any one "
            "level, home/# for all below.")
      .property("qos", &PhMqttSubscribeNode::qos, &PhMqttSubscribeNode::setQos)
      .meta(PhMeta::Label, "QoS")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "0: a message may be lost with the connection. 1: the broker "
            "gives it again until it arrived, so it may come twice.")
      .property("latest", &PhMqttSubscribeNode::latest,
                &PhMqttSubscribeNode::setLatest)
      .meta(PhMeta::Description,
            "Only the newest message each step, the older ones dropped: for "
            "a value that changes faster than the graph steps.");

  PhType<PhMqttPublishNode>("MqttPublishNode")
      .module("MQTT")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "MQTT Publish")
      .typeMeta(PhMeta::Description,
                "Publishes its payload to a topic when triggered, or whenever "
                "it changes. A list or an object is written as JSON.")
      .property("connection", &PhMqttPublishNode::connection,
                &PhMqttPublishNode::setConnection)
      .meta(PhMeta::Description, "The MQTT Connection asset to publish on.")
      .property("topic", &PhMqttPublishNode::topic,
                &PhMqttPublishNode::setTopic)
      .meta(PhMeta::Description,
            "Where to: home/hall/light. The input of the same name takes its "
            "place.")
      .property("qos", &PhMqttPublishNode::qos, &PhMqttPublishNode::setQos)
      .meta(PhMeta::Label, "QoS")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "0: sent once, and only while connected. 1: kept and sent until "
            "the broker has it, so it may arrive twice.")
      .property("retain", &PhMqttPublishNode::retain,
                &PhMqttPublishNode::setRetain)
      .meta(PhMeta::Description,
            "Has the broker keep it for who subscribes later: for a state "
            "(on, 21.5), not for an event. An empty payload removes it.")
      .property("onChange", &PhMqttPublishNode::onChange,
                &PhMqttPublishNode::setOnChange)
      .meta(PhMeta::Description,
            "Publishes the payload whenever it changes, up to once a step, "
            "without being triggered.");
}

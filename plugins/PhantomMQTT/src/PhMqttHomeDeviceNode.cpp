#include "PhMqttHomeDeviceNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include "PhMqttConnectionResource.hpp"
#include "PhMqttHomeDevice.hpp"

#include <algorithm>
#include <chrono>

PhMqttHomeDeviceNode::PhMqttHomeDeviceNode() {
  setName("Home Assistant Device");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("connected", "bool");
  addOutput("error", "string");
}

PhMqttHomeDeviceNode::~PhMqttHomeDeviceNode() = default;

template <typename T>
void PhMqttHomeDeviceNode::change(T &setting, const T &value,
                                  const char *property) {
  if (setting == value)
    return;
  setting = value;
  _device.reset();
  notifyPropertyChanged(property);
}

PhRef<PhMqttConnectionResource> PhMqttHomeDeviceNode::connection() const {
  return _connection;
}
void PhMqttHomeDeviceNode::setConnection(
    PhRef<PhMqttConnectionResource> connection) {
  if (_connection.shared() == connection.shared())
    return;
  _device.reset(); // while the old one is still connected
  _connection = connection.shared();
  notifyPropertyChanged("connection");
}

std::vector<std::shared_ptr<PhVariablesResource>>
PhMqttHomeDeviceNode::variables() const {
  return _variables;
}
void PhMqttHomeDeviceNode::setVariables(
    const std::vector<std::shared_ptr<PhVariablesResource>> &assets) {
  change(_variables, assets, "variables");
}
void PhMqttHomeDeviceNode::setWritable(bool writable) {
  change(_writable, writable, "writable");
}
void PhMqttHomeDeviceNode::setTitle(const std::string &title) {
  change(_title, title, "title");
}
void PhMqttHomeDeviceNode::setInterval(float seconds) {
  change(_interval, std::clamp(seconds, 0.1f, 3600.0f), "interval");
}
void PhMqttHomeDeviceNode::setDeviceId(const std::string &id) {
  change(_deviceId, id, "deviceId");
}
void PhMqttHomeDeviceNode::setDiscoveryPrefix(const std::string &prefix) {
  change(_discoveryPrefix, prefix, "discoveryPrefix");
}

void PhMqttHomeDeviceNode::onStart() {
  PhGraphNode::onStart();
  _started = true;
}

void PhMqttHomeDeviceNode::onStop() {
  _started = false;
  _device.reset();
}

void PhMqttHomeDeviceNode::process() {
  const auto connection = _connection.shared();
  std::string error;
  if (!connection) {
    error = "No connection: choose an MQTT Connection asset.";
  } else if (_started) {
    if (!_device) {
      PhMqttHomeDevice::Settings settings;
      settings.id =
          phMqttHomeId(_deviceId.empty() ? "phantom_" + id() : _deviceId);
      settings.title = _title.empty() ? "PhantomStudio" : _title;
      settings.prefix = _discoveryPrefix;
      settings.writable = _writable;
      settings.interval =
          std::chrono::milliseconds(static_cast<int64_t>(_interval * 1000.0f));
      settings.variables = _variables;
      _device =
          std::make_unique<PhMqttHomeDevice>(connection, std::move(settings));
    }
    _device->step();
    error = _device->error();
    if (const PhDiagnostic status = connection->status();
        error.empty() && status.severity == PhSeverity::Error)
      error = status.message;
  }
  findOutput("connected")
      ->setValue(PhVariant(connection && connection->connectionNumber() != 0));
  findOutput("error")->setValue(PhVariant(error));
}

PH_REGISTRATION {
  using N = PhMqttHomeDeviceNode;
  PhType<N>("MqttHomeDeviceNode")
      .module("MQTT")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Home Assistant Device")
      .typeMeta(PhMeta::Description,
                "Shows the variables of Variables assets in Home Assistant "
                "while the graph plays, as one device that dashboards and "
                "automations read and set. Home Assistant finds it by itself, "
                "through the MQTT broker both are connected to.")
      .property("connection", &N::connection, &N::setConnection)
      .meta(PhMeta::Description,
            "The MQTT Connection asset, to the broker Home Assistant uses.")
      .property("variables", &N::variables, &N::setVariables)
      .meta(PhMeta::Description, "The Variables assets to show.")
      .property("writable", &N::writable, &N::setWritable)
      .meta(PhMeta::Description,
            "Whether they can be set from Home Assistant, and by whoever else "
            "may publish to the broker. Off, they are only shown.")
      .property("title", &N::title, &N::setTitle)
      .meta(PhMeta::Description,
            "What the device is called there; PhantomStudio when empty.")
      .property("interval", &N::interval, &N::setInterval)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How often a value that keeps changing is told. Home Assistant "
            "records each one.")
      .property("deviceId", &N::deviceId, &N::setDeviceId)
      .meta(PhMeta::Description,
            "What Home Assistant knows the device by, whatever it is called. "
            "Empty makes one up that stays with this node. Two programs that "
            "play the same project at once need one each.")
      .property("discoveryPrefix", &N::discoveryPrefix, &N::setDiscoveryPrefix)
      .meta(PhMeta::Description,
            "The topic Home Assistant looks for devices under, when it is "
            "another there than homeassistant.");
}

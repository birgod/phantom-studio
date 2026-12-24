#include "graph/nodes/device/PhValuesSensorNode.hpp"

#include "core/PhColor.hpp"
#include "device/sensor/PhValues.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace {

// What Publish Values made `name` into, put together again; nothing when there
// is none of it.
PhVariant valueNamed(const PhChannels &channels, const std::string &name) {
  if (const auto number = channels.value(name))
    return PhVariant(*number);
  const auto parts = [&](std::string_view letters) {
    std::vector<float> found;
    for (const char letter : letters) {
      const auto part = channels.value(std::format("{}.{}", name, letter));
      if (!part)
        break;
      found.push_back(static_cast<float>(*part));
    }
    return found;
  };
  if (const auto c = parts("rgba"); c.size() >= 3)
    return PhVariant(std::make_shared<PhColor>(c[0], c[1], c[2],
                                               c.size() > 3 ? c[3] : 1.0f));
  const auto v = parts("xyzw");
  switch (v.size()) {
  case 0:
    return {};
  case 1:
    return PhVariant(static_cast<double>(v[0]));
  case 2:
    return PhVariant(std::make_shared<PhVector2f>(v[0], v[1]));
  case 3:
    return PhVariant(std::make_shared<PhVector3f>(v[0], v[1], v[2]));
  default:
    return PhVariant(std::make_shared<PhVector4f>(v[0], v[1], v[2], v[3]));
  }
}

} // namespace

struct PhValuesSensorNode::Impl {
  explicit Impl(PhValuesSensorNode *node) : status(node) {}

  std::string text;
  std::vector<std::string> pins;
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
  PhStatus status;
  PhValuesSensor::FramePtr frame;
  std::shared_ptr<PhChannels> channels;
};

PhValuesSensorNode::PhValuesSensorNode()
    : PhSensorNode(PhValuesSensor::kKind), _impl(std::make_unique<Impl>(this)) {
  setName("Values Sensor");
  _impl->status.info("Nothing has been received.");
  addOutput("values", "channels");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhValuesSensorNode::~PhValuesSensorNode() = default;

const std::string &PhValuesSensorNode::outputNames() const {
  return _impl->text;
}
void PhValuesSensorNode::setOutputNames(const std::string &names) {
  if (_impl->text == names)
    return;
  _impl->text = names;
  syncPins();
  notifyPropertyChanged("outputNames");
}

PhDiagnostic PhValuesSensorNode::status() const { return _impl->status.get(); }

void PhValuesSensorNode::syncPins() {
  // Put away, to come back with their wires when they are named again.
  for (const std::string &name : _impl->pins)
    if (PhGraphPort *port = findOutput(name))
      _impl->formerPins[name] = detachPort(port);
  _impl->pins.clear();
  for (const PhChannelPattern &word : PhChannelPattern::read(_impl->text)) {
    const std::string &name = word.word();
    if (std::ranges::find(_impl->pins, name) != _impl->pins.end() ||
        findOutput(name))
      continue;
    _impl->pins.push_back(name);
    if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addOutput(name, "any");
  }
}

void PhValuesSensorNode::process() {
  const auto sensor = current<PhValuesSensor>();
  const bool received = takeNew(sensor);
  if (received) {
    _impl->frame = sensor->latest();
    const auto &frame = *_impl->frame;
    // The names are the same sample after sample, and are kept.
    auto names = _impl->channels ? _impl->channels->names() : nullptr;
    if (!names || *names != frame.names)
      names = std::make_shared<const PhChannels::Names>(frame.names);
    std::vector<double> values = frame.values;
    values.resize(names->size());
    _impl->channels =
        std::make_shared<PhChannels>(std::move(names), std::move(values));
  }
  findOutput("values")->setValue(_impl->channels ? PhVariant(_impl->channels)
                                                 : PhVariant());
  findOutput("timestamp")
      ->setValue(_impl->frame
                     ? static_cast<double>(_impl->frame->stamp.hostTimeNs) *
                           1e-9
                     : 0.0);
  std::string missing;
  for (const std::string &name : _impl->pins) {
    PhVariant value =
        _impl->channels ? valueNamed(*_impl->channels, name) : PhVariant();
    if (_impl->channels && !value.isValid() && missing.empty())
      missing = name;
    findOutput(name)->setValue(std::move(value));
  }
  if (!_impl->channels)
    _impl->status.info("Nothing has been received.");
  else if (!missing.empty())
    _impl->status.warning(std::format("There is no {} among them.", missing));
  else
    _impl->status.ok(std::format("{} values", _impl->channels->size()));
  if (received)
    trigger("received");
}

PH_REGISTRATION {
  PhType<PhValuesSensorNode>("ValuesSensorNode")
      .module("Graph")
      .constructor<>()
      .base<PhSensorNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Values Sensor")
      .typeMeta(PhMeta::Description,
                "Named numbers of a device: what a Publish Values node gave a "
                "Graph Values asset, what a serial device prints, or a "
                "recording of either (Sensor Playback).")
      .property("outputNames", &PhValuesSensorNode::outputNames,
                &PhValuesSensorNode::setOutputNames)
      .meta(PhMeta::Description,
            "Those that have a pin of their own, such as held, position. A "
            "vector or a colour that was published is one again.")
      .readOnlyProperty("status", &PhValuesSensorNode::status);
}

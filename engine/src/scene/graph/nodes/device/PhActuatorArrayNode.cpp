#include "PhActuatorArrayNode.hpp"
#include "PhDeviceResource.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTensor.hpp"
#include <cmath>
#include <optional>
#include <vector>

namespace {

// "shoulder, elbow" -> {"shoulder", "elbow"}. Spaces around a name are not
// part of it.
std::vector<std::string> splitNames(const std::string &names) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= names.size()) {
    size_t end = names.find(',', start);
    if (end == std::string::npos)
      end = names.size();
    std::string name = names.substr(start, end - start);
    const size_t first = name.find_first_not_of(" \t");
    const size_t last = name.find_last_not_of(" \t");
    out.push_back(first == std::string::npos
                      ? std::string{}
                      : name.substr(first, last - first + 1));
    start = end + 1;
  }
  return out;
}

// The span [-1, 1] maps onto for this actuator, when it has one.
std::optional<PhActuatorRange> normalSpan(const PhActuator &actuator) {
  if (actuator.type() == PhActuatorType::Level ||
      actuator.type() == PhActuatorType::Switch)
    return PhActuatorRange{0.0f, 1.0f};
  const PhActuatorRange range = actuator.range();
  if (range.isLimited())
    return range;
  return std::nullopt;
}

float fromNormal(const PhActuator &actuator, float x) {
  const auto span = normalSpan(actuator);
  return span ? span->min + (x + 1.0f) * 0.5f * (span->max - span->min) : x;
}

float toNormal(const PhActuator &actuator, float value) {
  const auto span = normalSpan(actuator);
  return span ? (value - span->min) / (span->max - span->min) * 2.0f - 1.0f
              : value;
}

// Element i of a tensor as a float, whatever its float type; NaN when absent.
float elementOf(const PhTensor &tensor, int64_t i) {
  if (i >= tensor.elementCount())
    return std::nanf("");
  if (const float *f = tensor.floatData())
    return f[i];
  if (const double *d = tensor.doubleData())
    return static_cast<float>(d[i]);
  return std::nanf("");
}

} // namespace

struct PhActuatorArrayNode::Impl {
  PhResourceClaim<PhDeviceResource> device;
  std::string actuators;
  bool normalized = false;

  // What each slot was last sent, to send only what changed: a policy that
  // holds an output still does not re-command it every frame. Except a wheel
  // at speed, which is told again so that it stops when this does.
  struct Sent {
    const PhActuator *to = nullptr;
    float value = 0.0f;
  };
  std::vector<Sent> sent;
  int count = 0;

  // The actuators the command addresses, in its order. A name the device does
  // not have keeps its slot, empty, so the elements after it still land where
  // they were meant to.
  std::vector<std::shared_ptr<PhActuator>> resolve() const {
    auto *target = device.get();
    if (!target)
      return {};
    if (actuators.empty())
      return target->getActuators();
    std::vector<std::shared_ptr<PhActuator>> slots;
    for (const std::string &name : splitNames(actuators))
      slots.push_back(name.empty() ? nullptr : target->findActuator(name));
    return slots;
  }
};

PhActuatorArrayNode::PhActuatorArrayNode() : _impl(std::make_unique<Impl>()) {
  setName("Actuator Array");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("command", "tensor");
  addOutput("target", "tensor");
  addOutput("feedback", "tensor");
  addOutput("feedbackMask", "tensor");
}

PhActuatorArrayNode::~PhActuatorArrayNode() = default;

PhSharedRef<PhDeviceResource> PhActuatorArrayNode::device() const {
  return _impl->device.shared();
}

void PhActuatorArrayNode::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->sent.clear();
  notifyPropertyChanged("device");
}

const std::string &PhActuatorArrayNode::actuators() const {
  return _impl->actuators;
}

void PhActuatorArrayNode::setActuators(const std::string &names) {
  if (_impl->actuators == names)
    return;
  _impl->actuators = names;
  _impl->sent.clear();
  notifyPropertyChanged("actuators");
}

bool PhActuatorArrayNode::normalized() const { return _impl->normalized; }

void PhActuatorArrayNode::setNormalized(bool normalized) {
  if (_impl->normalized == normalized)
    return;
  _impl->normalized = normalized;
  _impl->sent.clear();
  notifyPropertyChanged("normalized");
}

int PhActuatorArrayNode::count() const { return _impl->count; }

void PhActuatorArrayNode::onLoad() {
  _impl->sent.clear();
  _impl->device.setActive(true);
}

void PhActuatorArrayNode::onUnload() { _impl->device.setActive(false); }

void PhActuatorArrayNode::process() {
  const auto slots = _impl->resolve();
  const auto n = static_cast<int64_t>(slots.size());
  _impl->count = static_cast<int>(n);
  _impl->sent.resize(slots.size());

  auto ins = getInputs();
  std::shared_ptr<PhTensor> command =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhTensor>();
  if (command && command->isValid()) {
    for (int64_t i = 0; i < n; ++i) {
      const auto &actuator = slots[i];
      float value = elementOf(*command, i);
      if (!actuator || std::isnan(value))
        continue;
      if (_impl->normalized)
        value = fromNormal(*actuator, value);
      auto &sent = _impl->sent[i];
      if (sent.to == actuator.get() && sent.value == value &&
          !actuator->needsRenewing(value))
        continue;
      actuator->command(value);
      sent = {actuator.get(), value};
    }
  }

  auto outs = getOutputs();
  if (n == 0) {
    for (auto &out : outs)
      out->setValue(PhVariant());
    return;
  }
  auto target = PhTensor::zeros({n});
  auto feedback = PhTensor::zeros({n});
  auto mask = PhTensor::zeros({n});
  for (int64_t i = 0; i < n; ++i) {
    const auto &actuator = slots[i];
    if (!actuator)
      continue;
    const auto shown = [&](float value) {
      return _impl->normalized ? toNormal(*actuator, value) : value;
    };
    if (actuator->hasTarget())
      target->floatData()[i] = shown(actuator->target());
    if (actuator->hasFeedback()) {
      feedback->floatData()[i] = shown(actuator->feedback());
      mask->floatData()[i] = 1.0f;
    }
  }
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(target));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(feedback));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(mask));
}

PH_REGISTRATION {
  PhType<PhActuatorArrayNode>("ActuatorArrayNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .property("device", &PhActuatorArrayNode::device,
                &PhActuatorArrayNode::setDevice)
      .meta(PhMeta::Description,
            "The device asset whose actuators to command: one robot, one "
            "simulated model.")
      .property(
          "actuators",
          [](const PhActuatorArrayNode &n) { return n.actuators(); },
          [](PhActuatorArrayNode &n, const std::string &v) {
            n.setActuators(v);
          })
      .meta(PhMeta::Description,
            "Which actuators, in tensor order, comma separated. Empty is all "
            "of the device's, in its order.")
      .property("normalized", &PhActuatorArrayNode::normalized,
                &PhActuatorArrayNode::setNormalized)
      .meta(PhMeta::Description,
            "Speak [-1, 1]: -1 is each actuator's range minimum, +1 its "
            "maximum.")
      .readonly_property("count", &PhActuatorArrayNode::count)
      .meta(PhMeta::Transient, true);
}

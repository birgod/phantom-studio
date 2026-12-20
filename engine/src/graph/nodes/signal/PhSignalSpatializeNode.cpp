#include "graph/nodes/signal/PhSignalSpatializeNode.hpp"

#include "audio/dsp/PhAudioSpatializer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

struct PhSignalSpatializeNode::Impl {
  float azimuth = 0.0f;
  float elevation = 0.0f;
  float distance = 1.0f;
  float gain = 1.0f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(PhSpatialParamCount);

  void publish() const {
    float values[PhSpatialParamCount];
    values[PhSpatialParamAzimuth] = azimuth;
    values[PhSpatialParamElevation] = elevation;
    values[PhSpatialParamDistance] = distance;
    values[PhSpatialParamGain] = gain;
    parameters->publish(values, PhSpatialParamCount);
  }
};

PhSignalSpatializeNode::PhSignalSpatializeNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Spatialize");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalSpatializeNode::~PhSignalSpatializeNode() = default;

float PhSignalSpatializeNode::azimuth() const { return _impl->azimuth; }
void PhSignalSpatializeNode::setAzimuth(float radians) {
  if (_impl->azimuth == radians)
    return;
  _impl->azimuth = radians;
  _impl->publish();
  notifyPropertyChanged("azimuth");
}

float PhSignalSpatializeNode::elevation() const { return _impl->elevation; }
void PhSignalSpatializeNode::setElevation(float radians) {
  if (_impl->elevation == radians)
    return;
  _impl->elevation = radians;
  _impl->publish();
  notifyPropertyChanged("elevation");
}

float PhSignalSpatializeNode::distance() const { return _impl->distance; }
void PhSignalSpatializeNode::setDistance(float metres) {
  if (_impl->distance == metres)
    return;
  _impl->distance = metres;
  _impl->publish();
  notifyPropertyChanged("distance");
}

float PhSignalSpatializeNode::gain() const { return _impl->gain; }
void PhSignalSpatializeNode::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  _impl->publish();
  notifyPropertyChanged("gain");
}

std::unique_ptr<PhAudioProcessor> PhSignalSpatializeNode::createProcessor(
    const PhAudioProcessSetup &setup) const {
  // The layout follows the bus this node was given, which is the device's
  // width, and the backend is the builtin until a plugin registers one.
  return phCreatePanningSpatializer()->createSourceProcessor(
      phDefaultSpeakerLayout(setup.outputChannels));
}

std::shared_ptr<const PhAudioParameters>
PhSignalSpatializeNode::parameters() const {
  return _impl->parameters;
}

int PhSignalSpatializeNode::outputChannels(int, int deviceChannels) const {
  return deviceChannels; // it fills the room, whatever the room is
}

PH_REGISTRATION {
  PhType<PhSignalSpatializeNode>("SignalSpatializeNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .type_meta(PhMeta::LiveOnly)
      .property("azimuth", &PhSignalSpatializeNode::azimuth,
                &PhSignalSpatializeNode::setAzimuth)
      .property("elevation", &PhSignalSpatializeNode::elevation,
                &PhSignalSpatializeNode::setElevation)
      .property("distance", &PhSignalSpatializeNode::distance,
                &PhSignalSpatializeNode::setDistance)
      .property("gain", &PhSignalSpatializeNode::gain,
                &PhSignalSpatializeNode::setGain);
}

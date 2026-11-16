#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Commands many actuators of one device at once from a tensor, and reports
// them back as tensors: the shape an ML policy and a simulator speak in. A
// robot arm on a servo bus, or a MuJoCo model, is one device with an actuator
// per joint; element i of "command" is actuator i.
//
// Which actuators, in which order: `actuators` names them, comma separated
// ("shoulder, elbow, wrist"); empty is all of the device's, in its order. An
// element the command does not reach is left as it was, and a NaN in it is
// refused by the actuator -- a diverging policy holds still rather than lunges.
//
// `normalized` speaks the [-1, 1] most policies are trained to: -1 is each
// actuator's range minimum and +1 its maximum (0..1 for a level, off/on for a
// switch), on the way in and on the way out. An actuator with no range passes
// its value through unchanged.
//
// Outputs, one element per actuator in the same order:
//   target       what each was told, after clamping
//   feedback     what each measured; 0 where it cannot
//   feedbackMask 1 where "feedback" is a measurement, 0 where it is not
// The device runs while the graph is loaded and stops, safe, when it unloads.
class PH_API PhActuatorArrayNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhActuatorArrayNode();
  ~PhActuatorArrayNode() override;

  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  const std::string &actuators() const;
  void setActuators(const std::string &names);

  bool normalized() const;
  void setNormalized(bool normalized);

  // How many actuators the command addresses now.
  int count() const;

  void process() override;

protected:
  void onLoad() override;
};

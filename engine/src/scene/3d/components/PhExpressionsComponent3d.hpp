#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <map>
#include <memory>
#include <string>

class PhSensorSourceResource;

// Drives this node's blend shapes (PhMorphTargetsComponent3d) from a device's
// Expressions sensor: a face tracker, a performer app (VMC's VSeeFace,
// Warudo). Each expression moves the target of the same name -- or, case
// aside, of a name that differs only so -- or the one `targets` names for it
// (an avatar whose mouth shape "A" is "Fcl_MTH_A"); an expression mapped to
// "" is left out.
//
// Laid over the weights set (PhMorphTargetsComponent3d::setLiveWeights): what
// is saved is the face as it was left. Runs while the scene is stopped too.
class PH_API PhExpressionsComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhExpressionsComponent3d();
  ~PhExpressionsComponent3d() override;

  PhExpressionsComponent3d(const PhExpressionsComponent3d &) = delete;
  PhExpressionsComponent3d &
  operator=(const PhExpressionsComponent3d &) = delete;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
  // The device's Expressions sensor. Empty: its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  // An expression's target, where it is not the one of the same name.
  std::map<std::string, std::string> getTargets() const;
  void setTargets(const std::map<std::string, std::string> &targets);
  // How much of each expression shows: 0 none, 1 all of it.
  double getWeight() const;
  void setWeight(double weight);

  PhDiagnostic getStatus() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

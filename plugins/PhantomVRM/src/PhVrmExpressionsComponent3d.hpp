#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <map>
#include <memory>
#include <string>

class PhSensorSourceResource;

// Shows a VRM avatar's expressions on its blend shapes. What shows is the
// weights set here (saved: a face posed in the editor); over them, a device's
// expressions (a face tracker, a VMC performer app; never saved); over those,
// the look expressions its look-at works out. Then binary expressions snap and
// overrides hold or fade the blink, look-at and mouth ones, as VRM says.
//
// A device's expression goes to the one `targets` names for it; else to the
// avatar's own of that name, case aside (an avatar made with ARKit's 52 takes
// a tracker's as they come); else to the preset a VRM 0.x or ARKit name stands
// for (VMC's "A", a tracker's jawOpen).
//
// On the avatar's root, in the late content pass: after the retarget and IK
// have posed it, and before its blend shapes move and its skins bend.
class PhVrmExpressionsComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVrmExpressionsComponent3d();
  ~PhVrmExpressionsComponent3d() override;

  PhVrmExpressionsComponent3d(const PhVrmExpressionsComponent3d &) = delete;
  PhVrmExpressionsComponent3d &
  operator=(const PhVrmExpressionsComponent3d &) = delete;

  // Every expression of the avatar and its weight, 0..1.
  std::map<std::string, double> getWeights() const;
  void setWeights(const std::map<std::string, double> &weights);
  double getExpressionWeight(const std::string &name) const;
  void setExpressionWeight(const std::string &name, double weight);

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
  // The device's Expressions sensor. Empty: its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;
  // A device's expression -> the avatar's, where the names do not say; an
  // empty one leaves the device's out.
  std::map<std::string, std::string> getTargets() const;
  void setTargets(const std::map<std::string, std::string> &targets);
  // How much of the device's expressions shows: 0 none, 1 all of it.
  double getDeviceWeight() const;
  void setDeviceWeight(double weight);

  // What each expression shows now, everything mixed.
  std::map<std::string, double> getShown() const;
  PhDiagnostic getStatus() const;

  // The look expressions the look-at works out (lookLeft, lookUp...), laid
  // over everything else this step; empty, none.
  void setLookWeights(std::map<std::string, float> weights);

  // Works the face out and lays it on the blend shapes, once a step.
  void show();

  bool hasLiveContent() const override;
  void lateUpdateContent() override;

protected:
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};

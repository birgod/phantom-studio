#pragma once

#include "graph/PhGraphNode.hpp"
#include "os/PhSystemPower.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Shuts down, restarts or puts to sleep this computer, `delay` seconds after
// its trigger: until then `cancel` keeps it on, and so does stopping the scene.
// Only where the person at the computer allowed it (PhPowerSettings).
class PH_API PhComputerPowerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComputerPowerNode();
  ~PhComputerPowerNode() override;

  PhPowerAction action() const;
  void setAction(PhPowerAction action);
  double delay() const;
  void setDelay(double seconds);
  bool force() const;
  void setForce(bool force);

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};

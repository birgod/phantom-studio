#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// HLSL of a person's own that is run for every point on the GPU (PhPointCode).
// The arguments of its main, after the point, are inputs. Code that reads what
// it left in the step before (previous) is a simulation of its own.
//
// While the code does not compile, the last that did goes on.
class PH_API PhPointCodeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // As many steps are made up for in one frame; what is more is let go of.
  static constexpr int MostSteps = 8;

  PhPointCodeNode();
  ~PhPointCodeNode() override;

  const std::string &code() const;
  void setCode(const std::string &code);
  // How many points it begins with when nothing is wired in.
  int count() const;
  void setCount(int count);
  // 0: one a frame.
  float stepRate() const;
  void setStepRate(float perSecond);

  // How far off code that looks for the points round one finds them, in metres.
  float nearbyReach() const;
  void setNearbyReach(float metres);
  // Whether the code does that.
  bool looksNearby() const;

  PhDiagnostic status() const;

  void setGraph(PhGraph *graph) override;
  bool needsGraphTick() const override;
  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  void syncPins();
  void follow();
  PhGraphPort *pinNamed(const std::string &name) const;
};

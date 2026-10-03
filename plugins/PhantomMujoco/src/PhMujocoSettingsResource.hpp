#pragma once

#include <PhPhysicsSettingsResource.hpp>

// MuJoCo solver tuning. These have no counterpart in other backends, which is
// exactly why they live on a provider-supplied settings resource instead of on
// the world component: the engine never has to know what a "cone" is.
//
// Defaults mirror MuJoCo's own, so an untouched settings resource changes
// nothing.
class PhMujocoSettingsResource : public PhPhysicsSettingsResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMujocoSettingsResource();
  ~PhMujocoSettingsResource() override;

  PhMujocoSettingsResource(const PhMujocoSettingsResource &) = delete;
  PhMujocoSettingsResource &
  operator=(const PhMujocoSettingsResource &) = delete;

  // mjtIntegrator: 0 Euler, 1 RK4, 2 implicit, 3 implicitfast, 4 discrete.
  int getIntegrator() const;
  void setIntegrator(int integrator);

  // mjtSolver: 0 PGS, 1 CG, 2 Newton.
  int getSolver() const;
  void setSolver(int solver);

  // mjtCone: 0 pyramidal, 1 elliptic.
  int getCone() const;
  void setCone(int cone);

  double getImpedanceRatio() const;
  void setImpedanceRatio(double ratio);

  int getIterations() const;
  void setIterations(int iterations);

  double getTolerance() const;
  void setTolerance(double tolerance);

  double getTimestep() const;
  void setTimestep(double timestep);

  // mjData arena size. 0 leaves MuJoCo's automatic size in effect.
  int getMemoryMegabytes() const;
  void setMemoryMegabytes(int memoryMegabytes);

  // 0 selects an automatic count, 1 disables the internal pool.
  int getThreadCount() const;
  void setThreadCount(int threadCount);
};

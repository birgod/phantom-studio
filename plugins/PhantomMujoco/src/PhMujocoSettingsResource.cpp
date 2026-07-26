#include "PhMujocoSettingsResource.hpp"
#include <PhReflection.hpp>
#include <algorithm>
#include <mujoco/mujoco.h>

struct PhMujocoSettingsResource::Impl {
  int integrator = mjINT_IMPLICITFAST;
  int solver = mjSOL_NEWTON;
  int iterations = 100;
  double tolerance = 1e-8;
  double timestep = 0.002;
};

PhMujocoSettingsResource::PhMujocoSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoSettingsResource::~PhMujocoSettingsResource() = default;

int PhMujocoSettingsResource::getIntegrator() const {
  return _impl->integrator;
}

void PhMujocoSettingsResource::setIntegrator(int integrator) {
  integrator = std::clamp(integrator, 0, static_cast<int>(mjINT_IMPLICITFAST));
  if (_impl->integrator == integrator)
    return;
  _impl->integrator = integrator;
  notifyPropertyChanged("integrator");
}

int PhMujocoSettingsResource::getSolver() const { return _impl->solver; }

void PhMujocoSettingsResource::setSolver(int solver) {
  solver = std::clamp(solver, 0, static_cast<int>(mjSOL_NEWTON));
  if (_impl->solver == solver)
    return;
  _impl->solver = solver;
  notifyPropertyChanged("solver");
}

int PhMujocoSettingsResource::getIterations() const {
  return _impl->iterations;
}

void PhMujocoSettingsResource::setIterations(int iterations) {
  iterations = std::max(1, iterations);
  if (_impl->iterations == iterations)
    return;
  _impl->iterations = iterations;
  notifyPropertyChanged("iterations");
}

double PhMujocoSettingsResource::getTolerance() const {
  return _impl->tolerance;
}

void PhMujocoSettingsResource::setTolerance(double tolerance) {
  tolerance = std::max(0.0, tolerance);
  if (_impl->tolerance == tolerance)
    return;
  _impl->tolerance = tolerance;
  notifyPropertyChanged("tolerance");
}

double PhMujocoSettingsResource::getTimestep() const { return _impl->timestep; }

void PhMujocoSettingsResource::setTimestep(double timestep) {
  timestep = std::max(1.0e-6, timestep);
  if (_impl->timestep == timestep)
    return;
  _impl->timestep = timestep;
  notifyPropertyChanged("timestep");
}

PH_REGISTRATION {
  PhType<PhMujocoSettingsResource>("PhMujocoSettingsResource")
      .module("Mujoco")
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("integrator", &PhMujocoSettingsResource::getIntegrator,
                &PhMujocoSettingsResource::setIntegrator)
      .property("solver", &PhMujocoSettingsResource::getSolver,
                &PhMujocoSettingsResource::setSolver)
      .property("iterations", &PhMujocoSettingsResource::getIterations,
                &PhMujocoSettingsResource::setIterations)
      .property("tolerance", &PhMujocoSettingsResource::getTolerance,
                &PhMujocoSettingsResource::setTolerance)
      .property("timestep", &PhMujocoSettingsResource::getTimestep,
                &PhMujocoSettingsResource::setTimestep);
}

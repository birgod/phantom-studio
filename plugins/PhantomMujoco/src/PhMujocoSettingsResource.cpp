#include "PhMujocoSettingsResource.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

#include <mujoco/mujoco.h>

struct PhMujocoSettingsResource::Impl {
  int integrator = mjINT_IMPLICITFAST;
  int solver = mjSOL_NEWTON;
  int cone = mjCONE_PYRAMIDAL;
  int frictionMix = mjFRICMIX_MAX;
  int solverMix = mjSOLMIX_AVERAGE;
  double impedanceRatio = 1.0;
  int iterations = 100;
  double tolerance = 1e-8;
  double timestep = 0.002;
  int noslipIterations = 0;
  int sdfIterations = 10;
  int sdfInitialPoints = 40;
  int disableFlags = 0;
  int enableFlags = 0;
  int memoryMegabytes = 0;
  int threadCount = 0;
};

PhMujocoSettingsResource::PhMujocoSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoSettingsResource::~PhMujocoSettingsResource() = default;

int PhMujocoSettingsResource::getIntegrator() const {
  return _impl->integrator;
}

void PhMujocoSettingsResource::setIntegrator(int integrator) {
  integrator = std::clamp(integrator, 0, static_cast<int>(mjINT_DISCRETE));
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

int PhMujocoSettingsResource::getCone() const { return _impl->cone; }

void PhMujocoSettingsResource::setCone(int cone) {
  cone = std::clamp(cone, 0, static_cast<int>(mjCONE_ELLIPTIC));
  if (_impl->cone == cone)
    return;
  _impl->cone = cone;
  notifyPropertyChanged("cone");
}

int PhMujocoSettingsResource::getFrictionMix() const {
  return _impl->frictionMix;
}

void PhMujocoSettingsResource::setFrictionMix(int mix) {
  mix = std::clamp(mix, 0, static_cast<int>(mjFRICMIX_MIN));
  if (_impl->frictionMix == mix)
    return;
  _impl->frictionMix = mix;
  notifyPropertyChanged("frictionMix");
}

int PhMujocoSettingsResource::getSolverMix() const { return _impl->solverMix; }

void PhMujocoSettingsResource::setSolverMix(int mix) {
  mix = std::clamp(mix, 0, static_cast<int>(mjSOLMIX_SERIES));
  if (_impl->solverMix == mix)
    return;
  _impl->solverMix = mix;
  notifyPropertyChanged("solverMix");
}

double PhMujocoSettingsResource::getImpedanceRatio() const {
  return _impl->impedanceRatio;
}

void PhMujocoSettingsResource::setImpedanceRatio(double ratio) {
  ratio = std::max(0.0, ratio);
  if (_impl->impedanceRatio == ratio)
    return;
  _impl->impedanceRatio = ratio;
  notifyPropertyChanged("impedanceRatio");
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

int PhMujocoSettingsResource::getNoslipIterations() const {
  return _impl->noslipIterations;
}

void PhMujocoSettingsResource::setNoslipIterations(int iterations) {
  iterations = std::max(0, iterations);
  if (_impl->noslipIterations == iterations)
    return;
  _impl->noslipIterations = iterations;
  notifyPropertyChanged("noslipIterations");
}

int PhMujocoSettingsResource::getSdfIterations() const {
  return _impl->sdfIterations;
}

void PhMujocoSettingsResource::setSdfIterations(int iterations) {
  iterations = std::max(1, iterations);
  if (_impl->sdfIterations == iterations)
    return;
  _impl->sdfIterations = iterations;
  notifyPropertyChanged("sdfIterations");
}

int PhMujocoSettingsResource::getSdfInitialPoints() const {
  return _impl->sdfInitialPoints;
}

void PhMujocoSettingsResource::setSdfInitialPoints(int points) {
  points = std::max(1, points);
  if (_impl->sdfInitialPoints == points)
    return;
  _impl->sdfInitialPoints = points;
  notifyPropertyChanged("sdfInitialPoints");
}

int PhMujocoSettingsResource::getDisableFlags() const {
  return _impl->disableFlags;
}

void PhMujocoSettingsResource::setDisableFlags(int flags) {
  if (_impl->disableFlags == flags)
    return;
  _impl->disableFlags = flags;
  notifyPropertyChanged("disableFlags");
}

int PhMujocoSettingsResource::getEnableFlags() const {
  return _impl->enableFlags;
}

void PhMujocoSettingsResource::setEnableFlags(int flags) {
  if (_impl->enableFlags == flags)
    return;
  _impl->enableFlags = flags;
  notifyPropertyChanged("enableFlags");
}

int PhMujocoSettingsResource::getMemoryMegabytes() const {
  return _impl->memoryMegabytes;
}

void PhMujocoSettingsResource::setMemoryMegabytes(int memoryMegabytes) {
  memoryMegabytes = std::clamp(memoryMegabytes, 0, 4096);
  if (_impl->memoryMegabytes == memoryMegabytes)
    return;
  _impl->memoryMegabytes = memoryMegabytes;
  notifyPropertyChanged("memoryMegabytes");
}

int PhMujocoSettingsResource::getThreadCount() const {
  return _impl->threadCount;
}

void PhMujocoSettingsResource::setThreadCount(int threadCount) {
  threadCount = std::clamp(threadCount, 0, 64);
  if (_impl->threadCount == threadCount)
    return;
  _impl->threadCount = threadCount;
  notifyPropertyChanged("threadCount");
}

PH_REGISTRATION {
  PhType<PhMujocoSettingsResource>("MujocoSettingsResource")
      .module("Mujoco")
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("integrator", &PhMujocoSettingsResource::getIntegrator,
                &PhMujocoSettingsResource::setIntegrator)
      .property("solver", &PhMujocoSettingsResource::getSolver,
                &PhMujocoSettingsResource::setSolver)
      .property("cone", &PhMujocoSettingsResource::getCone,
                &PhMujocoSettingsResource::setCone)
      .property("frictionMix", &PhMujocoSettingsResource::getFrictionMix,
                &PhMujocoSettingsResource::setFrictionMix)
      .property("solverMix", &PhMujocoSettingsResource::getSolverMix,
                &PhMujocoSettingsResource::setSolverMix)
      .property("impedanceRatio", &PhMujocoSettingsResource::getImpedanceRatio,
                &PhMujocoSettingsResource::setImpedanceRatio)
      .property("iterations", &PhMujocoSettingsResource::getIterations,
                &PhMujocoSettingsResource::setIterations)
      .property("tolerance", &PhMujocoSettingsResource::getTolerance,
                &PhMujocoSettingsResource::setTolerance)
      .property("timestep", &PhMujocoSettingsResource::getTimestep,
                &PhMujocoSettingsResource::setTimestep)
      .property("noslipIterations",
                &PhMujocoSettingsResource::getNoslipIterations,
                &PhMujocoSettingsResource::setNoslipIterations)
      .property("sdfIterations", &PhMujocoSettingsResource::getSdfIterations,
                &PhMujocoSettingsResource::setSdfIterations)
      .property("sdfInitialPoints",
                &PhMujocoSettingsResource::getSdfInitialPoints,
                &PhMujocoSettingsResource::setSdfInitialPoints)
      .property("disableFlags", &PhMujocoSettingsResource::getDisableFlags,
                &PhMujocoSettingsResource::setDisableFlags)
      .property("enableFlags", &PhMujocoSettingsResource::getEnableFlags,
                &PhMujocoSettingsResource::setEnableFlags)
      .property("memoryMegabytes",
                &PhMujocoSettingsResource::getMemoryMegabytes,
                &PhMujocoSettingsResource::setMemoryMegabytes)
      .property("threadCount", &PhMujocoSettingsResource::getThreadCount,
                &PhMujocoSettingsResource::setThreadCount);
}

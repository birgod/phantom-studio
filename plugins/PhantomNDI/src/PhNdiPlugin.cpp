#include "PhNdiPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhNdiOutputResource.hpp"
#include "PhNdiOutputTarget.hpp"
#include "PhNdiRuntime.hpp"
#include "PhNdiSources.hpp"

PhNdiPlugin::~PhNdiPlugin() {
  // Discovery first, then the runtime: the finder is an NDI object like any
  // other, and NDIlib_destroy() may only be called once they are all gone.
  PhNdiSources::shutdown();
  PhNdiRuntime::shutdown();
}

bool PhNdiPlugin::initialize() {
  // Nothing to register: PhNdiOutputResource is a reflected type, so it is an
  // asset the moment this module is loaded.
  //
  // Whether *this* machine can send is a separate question from whether the
  // project has an NDI output, and keeping them separate is the point: a show
  // authored with one keeps it when opened on a machine with no runtime, and
  // simply does not come up. Said once here, rather than by making the asset
  // type vanish.
  if (!PhNdiOutputTarget::available())
    PH_LOG_WARN("PhantomNDI: NDI outputs will not open here -- {}",
                PhNdiRuntime::error());
  return true;
}

void PhNdiPlugin::finalize() {
  // Every live target is an object of this module's classes, so it must be
  // destroyed before the module is unmapped -- the same reason codecs are
  // refreshed on unload.
  if (auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>())
    outputs->removeOutputsOfTargetType("NdiOutputResource");
}

PH_REGISTRATION {
  PhType<PhNdiPlugin>("NdiPlugin")
      .module("NDI")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhNdiPlugin::initialize)
      .method("finalize", &PhNdiPlugin::finalize);
}

PH_REGISTER_PLUGIN(PhNdiPlugin)

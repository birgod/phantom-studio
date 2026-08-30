#include "PhFtdiPlugin.hpp"
#include "PhFtdiProvider.hpp"

#include <PhEngine.hpp>
#include <PhPeripheralServer.hpp>
#include <PhReflection.hpp>

struct PhFtdiPlugin::Impl {
  std::shared_ptr<PhFtdiProvider> provider;
};

PhFtdiPlugin::PhFtdiPlugin() : _impl(std::make_unique<Impl>()) {}

PhFtdiPlugin::~PhFtdiPlugin() {
  // ⚠️ Last chance to hand back what belongs to this module, and the only
  // point where nothing of ours is still alive: PhPluginServer resets the
  // plugin instance immediately before unmapping the library. What has to be
  // gone by then is not only our own code but libusb's udev hotplug thread --
  // it lives in a shared object loaded on this plugin's behalf, and closing the
  // last ftdi context is what joins it. A thread left running here would be
  // executing unmapped code a few milliseconds later, with a stack no one can
  // read.
  _impl->provider.reset();
}

bool PhFtdiPlugin::initialize() {
  if (_impl->provider)
    return false;
  auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!server)
    return false;
  _impl->provider = std::make_shared<PhFtdiProvider>();
  // Every registered provider stays live, so the cables join whatever headers
  // the machine already has rather than replacing them.
  server->registerProvider(_impl->provider);
  return true;
}

void PhFtdiPlugin::finalize() {
  if (!_impl->provider)
    return;
  // Unregistering drops the server's handles, which is what closes the open
  // channels -- the provider holds them only weakly.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhPeripheralServer>())
    server->unregisterProvider(PhFtdiProvider::kName);
  _impl->provider.reset();
}

PH_REGISTRATION {
  PhType<PhFtdiPlugin>("FtdiPlugin")
      .module("Ftdi")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhFtdiPlugin::initialize)
      .method("finalize", &PhFtdiPlugin::finalize);
}

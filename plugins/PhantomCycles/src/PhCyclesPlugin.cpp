#include "PhCyclesPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhCyclesProvider.hpp"

#include <dlfcn.h>

namespace {
int ofThisModule;

// Keeps this module mapped for the rest of the process. Blosc, which OpenVDB
// compresses with, has fork() call it, and TBB's threads sleep on in its
// library: unmapped, the next process started or the next of them to wake would
// crash.
void pinModule() {
  Dl_info info{};
  // The extra reference is the point: it is never closed.
  if (dladdr(&ofThisModule, &info) && info.dli_fname)
    dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
}
} // namespace

bool PhCyclesPlugin::initialize() {
  pinModule();
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(std::make_shared<PhCyclesProvider>());
  return true;
}

// The server gives up a plugin's providers itself.
void PhCyclesPlugin::finalize() {}

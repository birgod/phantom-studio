#include "PhBrowserPlugin.hpp"

#include "PhBrowserHost.hpp"

bool PhBrowserPlugin::initialize() { return true; }

void PhBrowserPlugin::finalize() { PhBrowserHost::instance().shutdown(); }

PH_REGISTER_PLUGIN(PhBrowserPlugin)

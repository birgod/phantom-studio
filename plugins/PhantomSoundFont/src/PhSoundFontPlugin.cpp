#include "PhSoundFontPlugin.hpp"

// Nothing to register by hand: the asset and the node are reflected types,
// offered as soon as this module is loaded.
bool PhSoundFontPlugin::initialize() { return true; }

void PhSoundFontPlugin::finalize() {}

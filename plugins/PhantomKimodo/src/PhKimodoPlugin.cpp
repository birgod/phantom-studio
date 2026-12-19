#include "PhKimodoPlugin.hpp"

#include "PhKimodoPerformerComponent3d.hpp"

bool PhKimodoPlugin::initialize() { return true; }

// Performers that stopped mid-generation finish it before the code goes.
void PhKimodoPlugin::finalize() { PhKimodoPerformerComponent3d::joinAll(); }

#include "PhOpenCASCADEPlugin.hpp"

#include "PhStepReader.hpp"

bool PhOpenCASCADEPlugin::initialize() {
  PhStepReader::start();
  return true;
}

void PhOpenCASCADEPlugin::finalize() { PhStepReader::stop(); }

PH_REGISTER_PLUGIN(PhOpenCASCADEPlugin)

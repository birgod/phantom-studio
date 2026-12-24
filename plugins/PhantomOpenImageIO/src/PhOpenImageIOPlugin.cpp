#include "PhOpenImageIOPlugin.hpp"

#include <OpenImageIO/imageio.h>

bool PhOpenImageIOPlugin::initialize() {
  // As many as there are cores: again, after a shutdown() left none.
  OIIO::attribute("threads", 0);
  return true;
}

// Threads still there when a module is unmapped can hang the process.
void PhOpenImageIOPlugin::finalize() { OIIO::shutdown(); }

PH_REGISTER_PLUGIN(PhOpenImageIOPlugin)

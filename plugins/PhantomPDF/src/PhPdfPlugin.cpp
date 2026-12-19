#include "PhPdfPlugin.hpp"

#include "PhPdfDocumentCodec.hpp"

bool PhPdfPlugin::initialize() {
  phPdfiumInitialize();
  return true;
}

void PhPdfPlugin::finalize() { phPdfiumFinalize(); }

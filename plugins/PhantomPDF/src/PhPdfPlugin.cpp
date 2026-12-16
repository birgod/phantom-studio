#include "PhPdfPlugin.hpp"

#include "reflection/PhReflection.hpp"
#include "PhPdfDocumentCodec.hpp"

bool PhPdfPlugin::initialize() {
  phPdfiumInitialize();
  return true;
}

void PhPdfPlugin::finalize() { phPdfiumFinalize(); }

PH_REGISTRATION {
  PhType<PhPdfPlugin>("PdfPlugin")
      .module("PDF")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPdfPlugin::initialize)
      .method("finalize", &PhPdfPlugin::finalize);
}

#include "PhPdfiumPlugin.hpp"

#include <reflection/PhReflection.hpp>
#include "PhPdfDocumentCodec.hpp"

bool PhPdfiumPlugin::initialize() {
  phPdfiumInitialize();
  return true;
}

void PhPdfiumPlugin::finalize() { phPdfiumFinalize(); }

PH_REGISTRATION {
  PhType<PhPdfiumPlugin>("PdfiumPlugin")
      .module("Pdfium")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPdfiumPlugin::initialize)
      .method("finalize", &PhPdfiumPlugin::finalize);
}

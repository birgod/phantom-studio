#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Starts PDFium, whose PDF codec the knowledge bases then find by
// themselves (PhCodecRegistry).
class PhPdfiumPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhPdfiumPlugin)

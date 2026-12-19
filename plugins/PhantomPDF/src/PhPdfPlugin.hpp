#pragma once

#include "plugin/PhPlugin.hpp"

// Starts PDFium, whose PDF codec the knowledge bases then find by
// themselves (PhCodecRegistry).
class PhPdfPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhPdfPlugin)

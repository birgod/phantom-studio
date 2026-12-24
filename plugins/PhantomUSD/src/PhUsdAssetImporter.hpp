#pragma once

#include "asset/PhAssetImporter.hpp"

// Brings a stage into the project with everything it is composed of. A stage
// is rarely one file: it names other layers and textures by where they are from
// it, and a copy of it alone would find none of them. It comes in as one .usdz,
// which holds them all -- so that the asset can be moved, renamed and exported
// like any other.
//
// What needs none of that -- a reference to a file where it is, a .usdz, a file
// in the project already -- comes in as any file does.
class PhUsdAssetImporter : public PhAssetImporter {
public:
  std::string name() const override { return "usd"; }
  bool canImport(const PhImportProbe &probe) const override;
  std::vector<std::string>
  wouldReplace(const PhImportContext &context) const override;
  PhImportResult import(const PhImportContext &context) override;
};

#pragma once

#include "asset/PhAssetImporter.hpp"

// A volume that is numbered files (PhFileSequence), a frame each: whichever of
// them is given, all come along, into a folder called what they are, and are
// one asset. Given one after another, as a selection of them all is, they are
// still that one.
class PH_API PhSequenceAssetImporter : public PhAssetImporter {
public:
  std::string name() const override { return "sequence"; }
  bool canImport(const PhImportProbe &probe) const override;
  std::vector<std::string>
  wouldReplace(const PhImportContext &context) const override;
  PhImportResult import(const PhImportContext &context) override;
};

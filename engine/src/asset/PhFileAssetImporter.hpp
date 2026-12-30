#pragma once

#include "asset/PhAssetImporter.hpp"

// Catch-all for a single file: copies it into the project (or records it as an
// external reference) and writes one .asset beside it. What a model's file is
// read with -- its buffers, pictures and materials -- comes along, and all of
// it goes into a folder called what the file is. Accepts anything, at the
// lowest priority, so a format-specific importer always wins.
class PH_API PhFileAssetImporter : public PhAssetImporter {
public:
  std::string name() const override { return "file"; }
  int priority() const override { return -100; }
  bool canImport(const PhImportProbe &probe) const override {
    return !probe.isDirectory;
  }
  std::vector<std::string>
  wouldReplace(const PhImportContext &context) const override;
  PhImportResult import(const PhImportContext &context) override;
};

// Catch-all for a folder: copies the whole tree (so a multi-file model's
// sibling data travels with it) and writes a .asset for every importable file
// found, nested ones included. The folder then browses as ordinary assets
// rather than one opaque bundle.
class PH_API PhFolderAssetImporter : public PhAssetImporter {
public:
  std::string name() const override { return "folder"; }
  int priority() const override { return -100; }
  bool canImport(const PhImportProbe &probe) const override {
    return probe.isDirectory;
  }
  std::vector<std::string>
  wouldReplace(const PhImportContext &context) const override;
  PhImportResult import(const PhImportContext &context) override;
};

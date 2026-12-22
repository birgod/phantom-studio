#pragma once

#include "asset/PhAsset.hpp"
#include <reflection/PhApi.hpp>

#include <cstdint>
#include <string>
#include <vector>

class PhTypeInfo;

// What an importer is offered when the server asks "can you take this?".
struct PH_API PhImportProbe {
  std::string sourcePath;
  std::string extension; // lower-case, no dot; empty for a directory
  bool isDirectory = false;
  std::string header; // up to 16 leading bytes; empty for a directory

  static PhImportProbe forPath(const std::string &sourcePath);
};

// One import run. `mode` is a property of the run, not of the importer, so
// copy/reference is a caller's choice rather than a separate entry point.
struct PH_API PhImportContext {
  std::string sourcePath;
  std::string targetDir; // asset folder receiving the import
  PhAssetMode mode = PhAssetMode::Copy;
  // Importer-specific settings, TOML. Persisted on the asset and handed back
  // verbatim on reimport.
  std::string options;
  // Leave what the import would replace (wouldReplace), and take names that
  // are free instead.
  bool keepExisting = false;
};

struct PH_API PhImportedAsset {
  PhAsset asset;
  std::string assetPath; // where the .asset was written
};

// Importers produce any number of assets: a plain file yields one, a model
// folder yields one per importable file, a folder of plain data yields none.
// Multi-asset output is the normal case, not a special path -- so success is
// reported separately from the asset count.
struct PH_API PhImportResult {
  bool succeeded = false;
  std::vector<PhImportedAsset> assets;
  std::string mainAssetId; // the asset the caller should reveal/select, if any
  // Where it landed: a file's .asset, the folder a folder was copied to. Empty
  // from an importer that does not say.
  std::string path;

  static PhImportResult failure() { return {}; }
};

// Turns a file (or folder) into assets. Register one per format to teach the
// project a new import; plugins do the same through
// PhAssetServer::registerImporter, so nothing in the engine needs editing.
class PH_API PhAssetImporter {
public:
  virtual ~PhAssetImporter() = default;

  // Stable identifier, recorded on the assets it creates so reimport can find
  // this importer again.
  virtual std::string name() const = 0;

  // Higher wins when several importers accept the same source. The built-in
  // catch-all importers sit below zero so any registered format takes over.
  virtual int priority() const { return 0; }

  virtual bool canImport(const PhImportProbe &probe) const = 0;

  // Reflected type describing this importer's options, or null when it has
  // none. The editor builds the import-settings form from it.
  virtual PhTypeInfo *optionsType() const { return nullptr; }

  // The files (or the folder) already there that import() would write over, for
  // whoever asks before it does. Not the .asset of the same source: that one
  // keeps its id and its edits. An importer that answers here honours
  // PhImportContext::keepExisting.
  virtual std::vector<std::string>
  wouldReplace(const PhImportContext &context) const {
    (void)context;
    return {};
  }

  virtual PhImportResult import(const PhImportContext &context) = 0;
};

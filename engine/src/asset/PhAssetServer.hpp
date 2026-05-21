#pragma once

#include "PhAsset.hpp"
#include <PhApi.hpp>
#include <PhServerInterface.hpp>
#include <string>
#include <unordered_map>
#include <vector>

class PhResourceServer;

class PH_API PhAssetServer : public PhServerInterface {
public:
  bool initialize() override;
  void finalize() override;

  // ── Query ──────────────────────────────────────────────────────────────────

  const PhAsset *getById(const std::string &id) const;
  const PhAsset *getByPath(const std::string &assetPath) const;
  std::vector<const PhAsset *>
  getAssetsInDirectory(const std::string &dirPath) const;
  std::vector<const PhAsset *> allAssets() const;

  // ── Scan / load / unload ───────────────────────────────────────────────────

  // Load a single .asset file and register it.
  bool loadAsset(const std::string &assetPath);

  // Recursively scan a directory and load all .asset files found.
  int scanDirectory(const std::string &rootPath);

  void unloadAsset(const std::string &assetPath);

  // ── Import ─────────────────────────────────────────────────────────────────

  // Create a .asset in assetDir that references sourcePath (no file copy).
  bool importAsReference(const std::string &sourcePath,
                         const std::string &assetDir);

  // Copy sourcePath to assetDir keeping original filename, create .asset in
  // assetDir.
  bool importAsCopy(const std::string &sourcePath, const std::string &assetDir);

  // Create a blank .asset of the given type at assetPath.
  bool createAsset(const std::string &typeName, const std::string &assetPath);

  // ── Open / use ─────────────────────────────────────────────────────────────

  // Load the asset's source file into the given ResourceServer.
  bool openAsset(const std::string &assetPath, PhResourceServer *rs);

  // ── Helpers ────────────────────────────────────────────────────────────────

  // Map a file extension (lower-case, no dot) to an asset type name.
  static std::string typeForExtension(const std::string &ext);

  // Resolve the actual data path for an asset (reads .ref file if
  // mode=="reference").
  static std::string resolveSource(const PhAsset &asset);

  // Store project-local files under assets:// when possible.
  static std::string makeAssetSourcePath(const std::string &path);

  // List instantiable PhResource-derived type names via reflection.
  std::vector<std::string> availableAssetTypes() const;

private:
  bool registerAsset(PhAsset asset, const std::string &canonicalPath);

  std::unordered_map<std::string, PhAsset> _byPath; // canonical path → asset
  std::unordered_map<std::string, std::string> _idToPath; // id → canonical path
};

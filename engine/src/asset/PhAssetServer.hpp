#pragma once

#include "PhAsset.hpp"
#include <PhApi.hpp>
#include <PhSubsystem.hpp>
#include <string>
#include <unordered_map>
#include <vector>

class PhResourceServer;
class PhTypeInfo;

class PH_API PhAssetServer : public PhSubsystem {
public:
  bool initialize() override;
  void finalize() override;

  const PhAsset *getById(const std::string &id) const;
  const PhAsset *getByPath(const std::string &assetPath) const;
  PhAsset assetById(const std::string &id) const;
  PhAsset assetByPath(const std::string &assetPath) const;
  std::vector<const PhAsset *>
  getAssetsInDirectory(const std::string &dirPath) const;
  std::vector<const PhAsset *> allAssets() const;
  std::vector<std::string> assetPaths() const;
  // Asset paths (the keys used by getByPath) of assets whose reflected type is
  // typeName or derives from it. Used to populate asset pickers.
  std::vector<std::string> assetPathsOfType(const std::string &typeName) const;

  // Load a single .asset file and register it.
  bool loadAsset(const std::string &assetPath);

  // Recursively scan a directory and load all .asset files found.
  int scanDirectory(const std::string &rootPath);

  void unloadAsset(const std::string &assetPath);

  // Create a .asset in assetDir that references sourcePath (no file copy).
  bool importAsReference(const std::string &sourcePath,
                         const std::string &assetDir);

  // Copy sourcePath to assetDir keeping original filename, create .asset in
  // assetDir.
  bool importAsCopy(const std::string &sourcePath, const std::string &assetDir);

  // Copy a whole folder into assetDir (preserving its tree) and create a .asset
  // for each importable model at the folder root. Used for multi-file models
  // whose scene references sibling data (meshes/textures via a relative
  // assetdir), e.g. a MuJoCo MJCF with an assets/ subfolder.
  bool importFolderAsCopy(const std::string &sourceDir,
                          const std::string &assetDir);

  // Create a blank .asset of the given type at assetPath.
  bool createAsset(const std::string &typeName, const std::string &assetPath);

  // Move an asset (its .asset file and owned source) to the OS trash and
  // unregister it. Recoverable from the trash.
  bool deleteAsset(const std::string &assetPath);

  // Rename an asset's .asset file and owned source to newBaseName (no ext).
  bool renameAsset(const std::string &assetPath,
                   const std::string &newBaseName);

  // A collision-free base name (no extension) in dir: returns baseName, or
  // "baseName N" for the smallest N>=1 whose "<dir>/<name>.asset" is free.
  // excludePath (an existing .asset) is ignored, so renaming to the same name
  // does not bump it.
  std::string uniqueAssetBaseName(const std::string &dir,
                                  const std::string &baseName,
                                  const std::string &excludePath = {}) const;

  // Create a new folder named `name` under parentDir.
  bool createFolder(const std::string &parentDir, const std::string &name);

  // Move a folder (and unregister assets under it) to the OS trash.
  bool deleteFolder(const std::string &dirPath);

  // Rename a folder and rescan the assets under its new path.
  bool renameFolder(const std::string &dirPath, const std::string &newName);

  // Load the asset's source file into the given ResourceServer.
  bool openAsset(const std::string &assetPath, PhResourceServer *rs);

  // Write every opened instance-backed resource (internal assets whose source
  // is a .res TOML) back to its data file. Called on project save, mirroring
  // how scenes persist.
  void saveInstanceAssets(PhResourceServer *rs) const;

  // Open an asset by its id (resolves the path internally).
  bool openAssetById(const std::string &id, PhResourceServer *rs);

  // Async-create all non-scene assets in the ResourceServer cache.
  // Resources become available via rs->getById(id); load() runs in background.
  void preloadAll(PhResourceServer *rs);

  // Map a file extension (lower-case, no dot) to an asset type name.
  static std::string typeForExtension(const std::string &ext);

  // Absolute path of an asset's data file. Every mode names its file directly:
  // project-owned data through an assets:// URI, a reference through an
  // absolute external path.
  static std::string resolveSource(const PhAsset &asset);

  // Store project-local files under assets:// when possible.
  static std::string makeAssetSourcePath(const std::string &path);

  // List instantiable PhResource-derived type names via reflection.
  std::vector<std::string> availableAssetTypes() const;

  // Deserialize an instance-backed resource's .res TOML into `obj`, resolving
  // refType properties through the resource/asset servers. Instance-backed
  // resources (e.g. media player, video texture) call this from loadSource.
  static bool loadInstanceData(void *obj, PhTypeInfo *typeInfo,
                               const std::string &resPath);

private:
  bool registerAsset(PhAsset asset, const std::string &canonicalPath);

  std::unordered_map<std::string, PhAsset> _byPath; // canonical path → asset
  std::unordered_map<std::string, std::string> _idToPath; // id → canonical path
};

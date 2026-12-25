#pragma once

#include <reflection/PhApi.hpp>
#include <serialization/PhArchive.hpp>

#include <string>
#include <string_view>
#include <vector>

// How an asset's data file relates to the project.
//
//   Copy      - the data file was copied under /assets and belongs to the
//               project; deleting the asset deletes it.
//   Reference - `source` is an absolute path to a file outside the project.
//               The project never owns or deletes it.
//   Internal  - the asset is authored in-project; its data is a sibling .res
//               (resource instance) or .scene written by the engine.
enum class PhAssetMode { Copy, Reference, Internal };

// Where an asset was got from: the site, its author and the licence it is
// under there. Goes with the asset wherever it is copied to, for whoever has to
// credit it, or to know what may be done with it.
struct PH_API PhAssetOrigin {
  std::string provider; // the site: "Poly Haven"
  std::string id;       // what the site calls it
  std::string variant;  // which of what it offers: "2k"
  std::string url;      // its page
  std::vector<std::string> authors;
  std::string license; // an SPDX id where there is one: "CC0-1.0"
  std::string licenseUrl;
  std::string name; // what it is called there: "Old Chair"
  // The licence asks that nobody can take it out of the work it is used in: an
  // export hands it on only packed and encrypted.
  bool isProtected = false;
  // The licence allows no commercial use: an export says so.
  bool isNonCommercial = false;

  // It is brought in only by who agreed to its licence.
  bool isRestricted() const { return isProtected || isNonCommercial; }
  bool isEmpty() const { return provider.empty() && url.empty(); }
  bool operator==(const PhAssetOrigin &) const = default;
};

struct PH_API PhAsset {
  std::string id;
  std::string typeName;
  PhAssetMode mode = PhAssetMode::Copy;
  std::string source; // path or virtual URI to the actual data file
  std::string originalName;
  // Which PhAssetImporter produced this asset, and the settings it ran with
  // (TOML). Empty for internally authored assets. Reimport replays both.
  std::string importer;
  std::string importOptions;
  // What the user changed on a source-backed resource: the properties that
  // differ from what its source file produced, reapplied every time the file is
  // read. `overrides` is the resource itself, `subresourceOverrides` maps a
  // container's local ids ("tex:textures/0") to theirs. Empty for internal
  // assets, whose data file already holds everything.
  PhArchive overrides;
  PhArchive subresourceOverrides;
  // Empty for one that is not from a site (PhAssetSourceServer).
  PhAssetOrigin origin;

  bool isValid() const { return !id.empty() && !source.empty(); }
  // True when the data file lives in the project and dies with the asset.
  bool ownsSource() const { return mode != PhAssetMode::Reference; }

  static PhAsset load(const std::string &assetPath);
  bool save(const std::string &assetPath) const;

  static std::string generateId();
};

// Identity of a sub-asset published by a container asset (a mesh, material or
// texture inside an imported 3D model).
//
// The wire form is "<ownerId>#<localId>". Nothing outside this header should
// build or split that string: use these helpers so the convention lives in one
// place and can change without hunting through the codebase.
namespace PhSubAsset {

constexpr char Separator = '#';

PH_API bool isSubAsset(std::string_view id);
// "<ownerId>#<localId>". Returns ownerId unchanged when localId is empty.
PH_API std::string makeId(std::string_view ownerId, std::string_view localId);
// The part before the separator; the whole id when there is none.
PH_API std::string ownerOf(std::string_view id);
// The part after the separator; empty when there is none.
PH_API std::string localOf(std::string_view id);

} // namespace PhSubAsset

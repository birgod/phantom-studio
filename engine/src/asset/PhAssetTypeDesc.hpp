#pragma once

#include "asset/PhAsset.hpp"
#include <reflection/PhApi.hpp>

#include <string>
#include <string_view>
#include <vector>

// Everything the UI needs to know about an asset type, resolved once from the
// reflected type's metadata along its lineage (nearest declaration in the
// base-class chain wins).
//
// Adding an asset type -- including from a plugin -- is a matter of declaring
// metadata on its reflected type; no editor code changes.
//
//   PhType<PhMyResource>("MyResource")
//       .base<PhResource>()
//       .typeMeta(PhMeta::Extensions, "mypx")
//       .typeMeta(PhMeta::AssetKind, "myKind")    // browser category, icon key
//       .typeMeta(PhMeta::AssetPreview, "image")  // preview, thumbnail surface
//       .typeMeta(PhMeta::AssetIcon, "photo")     // tabler icon name
//       .typeMeta(PhMeta::AssetColor, "#ce9178"); // swatch colour
struct PH_API PhAssetTypeDesc {
  std::string typeName;
  // Coarse UI kind ("texture", "font", "material", ...). Defaults to the type
  // name so an undeclared type still round-trips through the browser.
  std::string kind;
  // Grouping label for the "New Asset" menu, from PhMeta::Category.
  std::string group;
  // Preview/thumbnail surface ("image", "video", "audio", "scene3d", ...).
  std::string preview;
  // Editor surface that opens this asset, from PhMeta::AssetEditor.
  std::string editorSurface;
  // "3D" | "Composite" | "Graph" for scene types, empty otherwise.
  std::string sceneKind;
  std::string icon;  // tabler icon name
  std::string color; // swatch colour
  std::vector<std::string> extensions;

  bool reflected = false;   // the type name resolves to a reflected type
  bool isScene = false;     // derives from PhScene
  bool isContainer = false; // publishes browsable subresources
  bool isResource = false;  // derives from PhResource
  bool creatable = false;   // offered by the "New Asset" menu
  bool preload = true;      // eligible for PhAssetServer::preloadAll
};

class PH_API PhAssetTypes {
public:
  // Cached; the returned reference stays valid until invalidate(). Unknown or
  // non-reflected names yield a desc with reflected == false and kind set to
  // the queried name.
  static const PhAssetTypeDesc &describe(const std::string &typeName);
  static const PhAssetTypeDesc &describe(const PhAsset &asset);

  // The reflected type a file of this extension imports as (leading dot and
  // case tolerated), or empty when nothing claims it -- the file still imports,
  // it just has no resource behind it. Cached alongside describe().
  // Of several types claiming one, the one that asks nothing of the file
  // (PhMeta::ClaimsFile). None of those that take only what they say yes to
  // (PhMeta::OnlyClaimed).
  static std::string typeForExtension(std::string_view extension);
  // The type the file at `path` imports as: of the types claiming its
  // extension, the first whose PhMeta::ClaimsFile method says it is theirs,
  // else typeForExtension's.
  static std::string typeForFile(const std::string &path);

  // Drop the cache after types appear or disappear (plugin load/unload).
  static void invalidate();
};

#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>

#include <cstdio>
#include <filesystem>
#include <gtest/gtest.h>

namespace {
namespace fs = std::filesystem;

// A throwaway project rooted in a temp dir, with an external source file to
// import from. Cleaned up on destruction.
struct TempProject {
  fs::path root;
  fs::path assets;
  fs::path externalXml;

  TempProject() {
    root = fs::temp_directory_path() /
           ("ph_asset_test_" + std::to_string(::getpid()) + "_" +
            std::to_string(counter()++));
    fs::remove_all(root);
    assets = root / "assets";
    fs::create_directories(assets);
    const fs::path ext = root / "external";
    fs::create_directories(ext);
    externalXml = ext / "balloons.xml";
    std::FILE *f = std::fopen(externalXml.string().c_str(), "w");
    std::fputs("<mujoco/>", f);
    std::fclose(f);
    PhFilePath::setProjectRoot(root);
  }
  ~TempProject() { fs::remove_all(root); }

  static int &counter() {
    static int c = 0;
    return c;
  }
};
} // namespace

// Deleting a copy-imported asset trashes both the .asset and the copied source.
TEST(PhAssetServerTest, DeleteAssetTrashesCopiedSource) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsCopy(p.externalXml.string(), p.assets.string()));

  const fs::path copied = p.assets / "balloons.xml";
  const fs::path assetFile = p.assets / "balloons.asset";
  ASSERT_TRUE(fs::exists(copied));
  ASSERT_TRUE(fs::exists(assetFile));

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_FALSE(fs::exists(copied)); // the data file must not be orphaned
}

// The registry can be out of sync with what the browser shows (a scan/path
// mismatch leaves the asset unregistered). Deleting must still trash the copied
// source read straight from the .asset on disk, not orphan it.
TEST(PhAssetServerTest, DeleteAssetTrashesSourceEvenWhenNotRegistered) {
  TempProject p;
  { // import with one server, then forget it
    PhAssetServer importer;
    importer.initialize();
    ASSERT_TRUE(
        importer.importAsCopy(p.externalXml.string(), p.assets.string()));
  }

  const fs::path copied = p.assets / "balloons.xml";
  const fs::path assetFile = p.assets / "balloons.asset";
  ASSERT_TRUE(fs::exists(copied));

  PhAssetServer as; // never scans, so getByPath(assetFile) is empty
  as.initialize();
  ASSERT_EQ(as.getByPath(assetFile.string()), nullptr);

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_FALSE(fs::exists(copied));
}

// A folder import copies the whole tree (so a multi-file model's sibling data
// travels with it) and registers every importable file -- nested data included
// -- as its own ordinary asset, so the folder browses as normal resources.
TEST(PhAssetServerTest, ImportFolderCopiesTreeAndRegistersNestedResources) {
  TempProject p;
  // A model folder: a root-level file plus nested data (png maps to a built-in
  // resource type here); both must be copied and each get its own .asset.
  const fs::path modelDir = p.root / "external" / "model";
  fs::create_directories(modelDir / "data");
  auto touch = [](const fs::path &f) {
    std::FILE *h = std::fopen(f.string().c_str(), "w");
    std::fputs("x", h);
    std::fclose(h);
  };
  touch(modelDir / "model.png");
  touch(modelDir / "data" / "nested.png");
  touch(modelDir / "data" / "notes.bin"); // not a resource type

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importFolderAsCopy(modelDir.string(), p.assets.string()));

  const fs::path dest = p.assets / "model";
  EXPECT_TRUE(fs::exists(dest / "model.png"));             // tree copied
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.png"));   // nested copied
  EXPECT_TRUE(fs::exists(dest / "model.asset"));           // root got an asset
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.asset")); // nested too
  EXPECT_FALSE(fs::exists(dest / "data" / "notes.asset")); // non-resource: none
  EXPECT_NE(as.getByPath((dest / "data" / "nested.asset").string()), nullptr);
}

// A reference asset names the external file directly (no .ref indirection), so
// deleting it must remove only the .asset; the external file belongs to the
// user and must survive.
TEST(PhAssetServerTest, DeleteAssetKeepsExternalReferenceSource) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsReference(p.externalXml.string(), p.assets.string()));

  const fs::path assetFile = p.assets / "balloons.asset";
  ASSERT_TRUE(fs::exists(assetFile));

  const PhAsset *asset = as.getByPath(assetFile.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->mode, PhAssetMode::Reference);
  EXPECT_FALSE(asset->ownsSource());
  EXPECT_EQ(PhAssetServer::resolveSource(*asset),
            fs::absolute(p.externalXml).string());

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_TRUE(fs::exists(p.externalXml)); // external source is left alone
}

// Renaming a reference asset renames the display name only; the external file
// it points at keeps its own name and location.
TEST(PhAssetServerTest, RenameReferenceAssetLeavesExternalFileAlone) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsReference(p.externalXml.string(), p.assets.string()));

  const fs::path assetFile = p.assets / "balloons.asset";
  ASSERT_TRUE(as.renameAsset(assetFile.string(), "renamed"));

  const fs::path renamed = p.assets / "renamed.asset";
  EXPECT_TRUE(fs::exists(renamed));
  EXPECT_TRUE(fs::exists(p.externalXml));

  const PhAsset *asset = as.getByPath(renamed.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->originalName, "renamed");
  EXPECT_EQ(PhAssetServer::resolveSource(*asset),
            fs::absolute(p.externalXml).string());
}

// The "<ownerId>#<localId>" sub-asset convention lives only in PhSubAsset;
// these pin its round-trip so callers never rebuild the string themselves.
TEST(PhSubAssetTest, RoundTripsOwnerAndLocalId) {
  const std::string id = PhSubAsset::makeId("owner-1", "mesh:m0");
  EXPECT_EQ(id, "owner-1#mesh:m0");
  EXPECT_TRUE(PhSubAsset::isSubAsset(id));
  EXPECT_EQ(PhSubAsset::ownerOf(id), "owner-1");
  EXPECT_EQ(PhSubAsset::localOf(id), "mesh:m0");
}

TEST(PhSubAssetTest, PlainIdIsItsOwnOwner) {
  EXPECT_FALSE(PhSubAsset::isSubAsset("owner-1"));
  EXPECT_EQ(PhSubAsset::ownerOf("owner-1"), "owner-1");
  EXPECT_TRUE(PhSubAsset::localOf("owner-1").empty());
}

TEST(PhSubAssetTest, EmptyLocalIdYieldsPlainId) {
  EXPECT_EQ(PhSubAsset::makeId("owner-1", ""), "owner-1");
  EXPECT_FALSE(PhSubAsset::isSubAsset(PhSubAsset::makeId("owner-1", "")));
}

// Asset paths carry the same fragment convention as ids.
TEST(PhSubAssetTest, WorksOnAssetPaths) {
  const std::string path =
      PhSubAsset::makeId("/p/assets/model.asset", "tex:t0");
  EXPECT_EQ(PhSubAsset::ownerOf(path), "/p/assets/model.asset");
  EXPECT_EQ(PhSubAsset::localOf(path), "tex:t0");
}

// A local id containing the separator keeps everything after the first one, so
// splitting stays stable.
TEST(PhSubAssetTest, SplitsOnTheFirstSeparatorOnly) {
  EXPECT_EQ(PhSubAsset::ownerOf("a#b#c"), "a");
  EXPECT_EQ(PhSubAsset::localOf("a#b#c"), "b#c");
}

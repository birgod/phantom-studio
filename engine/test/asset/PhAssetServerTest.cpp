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
    ASSERT_TRUE(importer.importAsCopy(p.externalXml.string(), p.assets.string()));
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
  EXPECT_TRUE(fs::exists(dest / "model.png"));           // tree copied
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.png")); // nested copied
  EXPECT_TRUE(fs::exists(dest / "model.asset"));         // root got an asset
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.asset")); // nested too
  EXPECT_FALSE(fs::exists(dest / "data" / "notes.asset")); // non-resource: none
  EXPECT_NE(as.getByPath((dest / "data" / "nested.asset").string()), nullptr);
}

// A referenced asset owns only its project-local .ref; the external file it
// points to belongs to the user and must survive the delete.
TEST(PhAssetServerTest, DeleteAssetKeepsExternalReferenceSource) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsReference(p.externalXml.string(), p.assets.string()));

  const fs::path refFile = p.assets / "balloons.ref";
  const fs::path assetFile = p.assets / "balloons.asset";
  ASSERT_TRUE(fs::exists(refFile));

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_FALSE(fs::exists(refFile));       // project-local, goes with the asset
  EXPECT_TRUE(fs::exists(p.externalXml));  // external source is left alone
}

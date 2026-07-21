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

#include <PhAsset.hpp>
#include <PhAssetImporter.hpp>
#include <PhAssetServer.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>

#include <cstdio>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>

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
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);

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
    ASSERT_TRUE(importer.importAsset(p.externalXml.string(), p.assets.string())
                    .succeeded);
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
  ASSERT_TRUE(as.importAsset(modelDir.string(), p.assets.string()).succeeded);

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
  ASSERT_TRUE(as.importAsset(p.externalXml.string(), p.assets.string(),
                             PhAssetMode::Reference)
                  .succeeded);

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
  ASSERT_TRUE(as.importAsset(p.externalXml.string(), p.assets.string(),
                             PhAssetMode::Reference)
                  .succeeded);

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

// ── Importer registry ───────────────────────────────────────────────────────

namespace {

// A format-specific importer: claims .widget files, produces two assets from
// one source, and echoes its options so reimport can be observed.
class WidgetImporter : public PhAssetImporter {
public:
  int runCount = 0;
  std::string lastOptions;

  std::string name() const override { return "widget"; }
  int priority() const override { return 10; }
  bool canImport(const PhImportProbe &probe) const override {
    return probe.extension == "widget";
  }
  PhImportResult import(const PhImportContext &context) override {
    ++runCount;
    lastOptions = context.options;

    const fs::path src = context.sourcePath;
    const fs::path dir = context.targetDir;
    PhImportResult result;
    for (const char *suffix : {"", "-extra"}) {
      const fs::path data = dir / (src.stem().string() + suffix + ".widget");
      std::FILE *h = std::fopen(data.string().c_str(), "w");
      std::fputs("w", h);
      std::fclose(h);

      PhImportedAsset imported;
      imported.assetPath =
          (dir / (src.stem().string() + suffix + ".asset")).string();
      imported.asset.id = PhAsset::generateId();
      imported.asset.typeName = "WidgetResource";
      imported.asset.mode = PhAssetMode::Copy;
      imported.asset.source = data.string();
      imported.asset.originalName = src.stem().string() + suffix;
      result.assets.push_back(std::move(imported));
    }
    result.mainAssetId = result.assets.front().asset.id;
    result.succeeded = true;
    return result;
  }
};

fs::path writeFile(const fs::path &path, const char *text) {
  fs::create_directories(path.parent_path());
  std::FILE *h = std::fopen(path.string().c_str(), "w");
  std::fputs(text, h);
  std::fclose(h);
  return path;
}

} // namespace

// A registered importer outranks the catch-all for the extension it claims.
TEST(PhAssetImporterTest, FormatImporterBeatsTheCatchAll) {
  TempProject p;
  PhAssetServer as;
  as.initialize();

  const fs::path widget = writeFile(p.root / "external" / "dial.widget", "w");
  EXPECT_EQ(as.importerFor(widget.string())->name(), "file");

  as.registerImporter(std::make_shared<WidgetImporter>());
  EXPECT_EQ(as.importerFor(widget.string())->name(), "widget");
  // Other extensions still fall through to the catch-alls.
  EXPECT_EQ(as.importerFor(p.externalXml.string())->name(), "file");
  EXPECT_EQ(as.importerFor(p.assets.string())->name(), "folder");

  as.unregisterImporter("widget");
  EXPECT_EQ(as.importerFor(widget.string())->name(), "file");
}

// One source may yield several assets; all of them are written and registered.
TEST(PhAssetImporterTest, MultiAssetImportRegistersEveryAsset) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  as.registerImporter(std::make_shared<WidgetImporter>());

  const fs::path widget = writeFile(p.root / "external" / "dial.widget", "w");
  const PhImportResult result =
      as.importAsset(widget.string(), p.assets.string());

  ASSERT_TRUE(result.succeeded);
  ASSERT_EQ(result.assets.size(), 2u);
  EXPECT_EQ(result.mainAssetId, result.assets.front().asset.id);
  for (const auto &imported : result.assets) {
    EXPECT_TRUE(fs::exists(imported.assetPath));
    EXPECT_NE(as.getByPath(imported.assetPath), nullptr);
    // The producing importer is recorded so reimport can find it again.
    EXPECT_EQ(as.getByPath(imported.assetPath)->importer, "widget");
  }
}

// Reimport re-runs the recorded importer with the recorded options and keeps
// the asset id, so references into the asset survive.
TEST(PhAssetImporterTest, ReimportReplaysTheImporterAndKeepsTheId) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  auto importer = std::make_shared<WidgetImporter>();
  as.registerImporter(importer);

  const fs::path widget = writeFile(p.root / "external" / "dial.widget", "w");
  ASSERT_TRUE(as.importAsset(widget.string(), p.assets.string(),
                             PhAssetMode::Copy, "scale = 2")
                  .succeeded);
  EXPECT_EQ(importer->runCount, 1);
  EXPECT_EQ(importer->lastOptions, "scale = 2");

  const fs::path assetFile = p.assets / "dial.asset";
  const std::string originalId = as.getByPath(assetFile.string())->id;
  EXPECT_EQ(as.getByPath(assetFile.string())->importOptions, "scale = 2");

  ASSERT_TRUE(as.reimport(assetFile.string()));
  EXPECT_EQ(importer->runCount, 2);
  EXPECT_EQ(importer->lastOptions, "scale = 2"); // options replayed

  const PhAsset *after = as.getByPath(assetFile.string());
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->id, originalId); // references stay valid
  EXPECT_EQ(after->importer, "widget");
}

// An internally authored asset has no importer to replay.
TEST(PhAssetImporterTest, ReimportRejectsInternalAssets) {
  TempProject p;
  PhAssetServer as;
  as.initialize();

  const fs::path assetFile = p.assets / "clip.asset";
  ASSERT_TRUE(as.createAsset("PhScriptResource", assetFile.string()));
  ASSERT_NE(as.getByPath(assetFile.string()), nullptr);
  EXPECT_TRUE(as.getByPath(assetFile.string())->importer.empty());
  EXPECT_FALSE(as.reimport(assetFile.string()));
  EXPECT_FALSE(as.reimport((p.assets / "nope.asset").string()));
}

// The catch-all importers record themselves too, so an ordinary file import is
// reimportable with no extra work.
TEST(PhAssetImporterTest, CatchAllImportsAreReimportable) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);

  const fs::path assetFile = p.assets / "balloons.asset";
  const PhAsset *asset = as.getByPath(assetFile.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->importer, "file");

  const std::string originalId = asset->id;
  EXPECT_TRUE(as.reimport(assetFile.string()));
  EXPECT_EQ(as.getByPath(assetFile.string())->id, originalId);
}

#include <asset/PhAsset.hpp>
#include <asset/PhAssetImporter.hpp>
#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <audio/PhNoteClip.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/audio/PhNoteClipResource.hpp>
#include <resource/text/PhTextResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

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

// Whoever shows the project hears of an import, whoever did it, with the asset
// paths it registered; once removed, not any more.
TEST(PhAssetServerTest, ImportTellsWhoListens) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  std::vector<std::string> heard;
  int calls = 0;
  const auto id = as.changed().connect([&](const PhAssetsChangedEvent &event) {
    ++calls;
    heard = event.paths;
  });
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);
  EXPECT_EQ(calls, 1);
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_TRUE(fs::equivalent(heard.front(), p.assets / "balloons.asset"));

  as.changed().disconnect(id);
  ASSERT_TRUE(as.importAsset(p.externalXml.string(), p.assets.string(),
                             PhAssetMode::Reference)
                  .succeeded);
  EXPECT_EQ(calls, 1);
}

// Not only an import: whatever adds, removes or renames assets or folders
// tells, so a view of the project follows a remote tool's or a script's edits
// as it follows its own.
TEST(PhAssetServerTest, EveryChangeTellsWhoListens) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  std::vector<std::vector<std::string>> heard;
  const auto id = as.changed().connect(
      [&](const PhAssetsChangedEvent &event) { heard.push_back(event.paths); });
  const auto told = [&](const fs::path &path) {
    for (const auto &paths : heard)
      for (const std::string &each : paths)
        if (fs::path(each).lexically_normal() == path.lexically_normal())
          return true;
    return false;
  };

  const fs::path made = p.assets / "Made.asset";
  ASSERT_TRUE(as.createAsset("TextResource", made.string(), "", ""));
  EXPECT_TRUE(told(made));

  heard.clear();
  ASSERT_TRUE(as.renameAsset(made.string(), "Renamed"));
  EXPECT_TRUE(told(p.assets / "Renamed.asset"));

  heard.clear();
  ASSERT_TRUE(as.createFolder(p.assets.string(), "Folder"));
  EXPECT_TRUE(told(p.assets / "Folder"));

  heard.clear();
  ASSERT_TRUE(as.deleteAsset((p.assets / "Renamed.asset").string()));
  EXPECT_TRUE(told(p.assets / "Renamed.asset"));

  as.changed().disconnect(id);
}

// A type name nothing answers to (a typo, two words) makes no asset: one
// would be written that nothing can open.
TEST(PhAssetServerTest, CreatingAnUnknownTypeIsRefused) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const fs::path made = p.assets / "Bus.asset";
  EXPECT_FALSE(as.createAsset("FeetechBusResource Bus", made.string(), "", ""));
  EXPECT_FALSE(fs::exists(made));
  // Nor does one that is only what its kinds have in common.
  EXPECT_FALSE(as.createAsset("Material3dResource", made.string(), "", ""));
  EXPECT_FALSE(fs::exists(made));
  EXPECT_TRUE(as.createAsset("TextResource", made.string(), "", ""));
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
  ASSERT_EQ(as.findByPath(assetFile.string()), nullptr);

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_FALSE(fs::exists(copied));
}

// A folder import copies the whole tree (so a multi-file model's sibling data
// travels with it) and registers every importable file -- nested data included
// -- as its own ordinary asset, so the folder browses as normal resources.
// The vertex shader some ISF shaders have beside them is a part of them.
TEST(PhAssetServerTest, AFileBringsWhatBelongsToIt) {
  TempProject p;
  const fs::path outside = p.root / "external";
  fs::create_directories(outside);
  for (const char *name : {"blur.fs", "blur.vs", "blur.txt"})
    std::ofstream(outside / name) << name;

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset((outside / "blur.fs").string(), p.assets.string())
                  .succeeded);
  EXPECT_TRUE(fs::exists(p.assets / "blur.fs"));
  EXPECT_TRUE(fs::exists(p.assets / "blur.vs"));
  EXPECT_FALSE(fs::exists(p.assets / "blur.txt"));
  EXPECT_FALSE(fs::exists(p.assets / "blur.vs.asset"));
}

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
  EXPECT_NE(as.findByPath((dest / "data" / "nested.asset").string()), nullptr);
}

// Different importable files can share a stem. Give each a descriptor instead
// of letting recursive-directory order decide which one owns model.asset.
TEST(PhAssetServerTest, ImportFolderDisambiguatesSameStemResources) {
  TempProject p;
  const fs::path modelDir = p.root / "external" / "same-stem";
  fs::create_directories(modelDir);
  const auto write = [](const fs::path &path, const char *contents) {
    std::FILE *file = std::fopen(path.string().c_str(), "w");
    std::fputs(contents, file);
    std::fclose(file);
  };
  write(modelDir / "model.gltf", "{}");
  write(modelDir / "model.obj", "o model");
  write(modelDir / "model.png", "png");

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset(modelDir.string(), p.assets.string()).succeeded);

  const fs::path dest = p.assets / "same-stem";
  EXPECT_FALSE(fs::exists(dest / "model.asset"));
  for (const char *name :
       {"model.gltf.asset", "model.obj.asset", "model.png.asset"}) {
    EXPECT_TRUE(fs::exists(dest / name)) << name;
    EXPECT_NE(as.findByPath((dest / name).string()), nullptr) << name;
  }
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

  const PhAsset *asset = as.findByPath(assetFile.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->mode, PhAssetMode::Reference);
  EXPECT_FALSE(asset->ownsSource());
  EXPECT_EQ(PhAssetServer::resolveSource(*asset),
            fs::absolute(p.externalXml).string());

  EXPECT_TRUE(as.deleteAsset(assetFile.string()));
  EXPECT_FALSE(fs::exists(assetFile));
  EXPECT_TRUE(fs::exists(p.externalXml)); // external source is left alone
}

// A project kept in a repository beside the data it uses (a server's movies):
// a reference to a file in that repository is recorded from the project, so a
// clone anywhere else finds it. One outside the repository keeps its absolute
// path.
TEST(PhAssetServerTest, AReferenceInTheProjectsRepositoryIsRelative) {
  const fs::path repo = fs::temp_directory_path() /
                        ("ph_asset_repo_" + std::to_string(::getpid()));
  fs::remove_all(repo);
  fs::create_directories(repo / ".git");
  fs::create_directories(repo / "server" / "movies");
  fs::create_directories(repo / "phantom" / "assets");
  {
    std::FILE *f = std::fopen(
        (repo / "server" / "movies" / "gate.xml").string().c_str(), "w");
    std::fputs("<mujoco/>", f);
    std::fclose(f);
  }
  TempProject outside; // a file in no repository
  PhFilePath::setProjectRoot(repo / "phantom");

  PhAssetServer as;
  as.initialize();
  const fs::path assets = repo / "phantom" / "assets";
  ASSERT_TRUE(as.importAsset((repo / "server" / "movies" / "gate.xml").string(),
                             assets.string(), PhAssetMode::Reference)
                  .succeeded);
  const PhAsset *asset = as.findByPath((assets / "gate.asset").string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->source, "project://../server/movies/gate.xml");
  EXPECT_TRUE(fs::exists(PhAssetServer::resolveSource(*asset)));

  ASSERT_TRUE(as.importAsset(outside.externalXml.string(), assets.string(),
                             PhAssetMode::Reference)
                  .succeeded);
  const PhAsset *far = as.findByPath((assets / "balloons.asset").string());
  ASSERT_NE(far, nullptr);
  EXPECT_EQ(far->source, fs::absolute(outside.externalXml).string());

  PhFilePath::setProjectRoot(outside.root);
  std::error_code error;
  fs::remove_all(repo, error);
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

  const PhAsset *asset = as.findByPath(renamed.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->originalName, "renamed");
  EXPECT_EQ(PhAssetServer::resolveSource(*asset),
            fs::absolute(p.externalXml).string());
}

// A paste next to the original: the copy is numbered, gets an id of its own,
// and owns a data file of its own -- deleting either must not take the other's.
TEST(PhAssetServerTest, CopyBesideTheOriginalNumbersItAndOwnsItsData) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);
  const fs::path original = p.assets / "balloons.asset";

  const std::string copied = as.copy(original.string(), p.assets.string());
  ASSERT_FALSE(copied.empty());
  EXPECT_TRUE(fs::equivalent(copied, p.assets / "balloons 1.asset"));
  EXPECT_TRUE(fs::exists(p.assets / "balloons 1.xml"));

  const PhAsset *a = as.findByPath(original.string());
  const PhAsset *b = as.findByPath(copied);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_NE(a->id, b->id);
  EXPECT_EQ(b->originalName, "balloons 1");
  EXPECT_TRUE(fs::equivalent(PhAssetServer::resolveSource(*b),
                             p.assets / "balloons 1.xml"));

  ASSERT_TRUE(as.deleteAsset(copied));
  EXPECT_TRUE(fs::exists(p.assets / "balloons.xml"));
}

// Into another folder the names are free, so they are kept -- the data file's
// too, which is what other files name it by.
TEST(PhAssetServerTest, CopyIntoAnotherFolderKeepsTheNames) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);
  const fs::path sub = p.assets / "sub";
  fs::create_directories(sub);

  const std::string copied =
      as.copy((p.assets / "balloons.asset").string(), sub.string());
  ASSERT_FALSE(copied.empty());
  EXPECT_TRUE(fs::exists(sub / "balloons.asset"));
  EXPECT_TRUE(fs::exists(sub / "balloons.xml"));
  const PhAsset *b = as.findByPath(copied);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(b->originalName, "balloons");
}

// A reference owns nothing, so its copy is a second reference to the same
// external file rather than a copy of it.
TEST(PhAssetServerTest, CopyOfAReferencePointsAtTheSameFile) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset(p.externalXml.string(), p.assets.string(),
                             PhAssetMode::Reference)
                  .succeeded);

  const std::string copied =
      as.copy((p.assets / "balloons.asset").string(), p.assets.string());
  ASSERT_FALSE(copied.empty());
  EXPECT_FALSE(fs::exists(p.assets / "balloons 1.xml"));
  const PhAsset *b = as.findByPath(copied);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(b->mode, PhAssetMode::Reference);
  EXPECT_EQ(PhAssetServer::resolveSource(*b),
            fs::absolute(p.externalXml).string());
}

// A folder copies whole. Each asset in it is copied as an asset (a fresh id),
// and the data the assets own comes along with them once, not a second time as
// a loose file.
TEST(PhAssetServerTest, CopyFolderCopiesEveryAssetOnce) {
  TempProject p;
  const fs::path modelDir = p.root / "external" / "model";
  fs::create_directories(modelDir / "data");
  auto touch = [](const fs::path &f) {
    std::FILE *h = std::fopen(f.string().c_str(), "w");
    std::fputs("x", h);
    std::fclose(h);
  };
  touch(modelDir / "model.png");
  touch(modelDir / "data" / "nested.png");
  touch(modelDir / "data" / "notes.bin");

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset(modelDir.string(), p.assets.string()).succeeded);
  const fs::path source = p.assets / "model";

  const std::string copied = as.copy(source.string(), p.assets.string());
  ASSERT_FALSE(copied.empty());
  const fs::path dest = p.assets / "model 1";
  EXPECT_TRUE(fs::equivalent(copied, dest));
  EXPECT_TRUE(fs::exists(dest / "model.asset"));
  EXPECT_TRUE(fs::exists(dest / "model.png"));
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.asset"));
  EXPECT_TRUE(fs::exists(dest / "data" / "nested.png"));
  EXPECT_TRUE(fs::exists(dest / "data" / "notes.bin"));
  size_t entries = 0;
  for ([[maybe_unused]] const auto &entry : fs::directory_iterator(dest))
    ++entries;
  EXPECT_EQ(entries, 3u) << "model.asset, model.png and data -- nothing twice";

  const PhAsset *a = as.findByPath((source / "model.asset").string());
  const PhAsset *b = as.findByPath((dest / "model.asset").string());
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_NE(a->id, b->id);
  EXPECT_TRUE(
      fs::equivalent(PhAssetServer::resolveSource(*b), dest / "model.png"));
}

// Into itself, a folder copy would go on copying what it had just made.
TEST(PhAssetServerTest, CopyFolderIntoItselfIsRefused) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const fs::path folder = p.assets / "folder";
  fs::create_directories(folder / "inner");

  EXPECT_TRUE(as.copy(folder.string(), folder.string()).empty());
  EXPECT_TRUE(as.copy(folder.string(), (folder / "inner").string()).empty());
  EXPECT_FALSE(fs::exists(folder / "folder"));
  EXPECT_FALSE(fs::exists(folder / "inner" / "folder"));
}

// An open instance asset is copied as it is now, not as it was last saved:
// the copy is of what the Property panel shows.
TEST(PhAssetServerTest, CopyOfAnOpenInstanceAssetTakesItsCurrentValues) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();

  const std::string box = (p.assets / "Box.asset").string();
  ASSERT_TRUE(as.createAsset("BoxMesh3dResource", box));
  auto boxRes =
      std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  ASSERT_NE(boxRes, nullptr);
  boxRes->setSize({2.0f, 3.0f, 4.0f}); // not saved

  const std::string copied = as.copy(box, p.assets.string());
  ASSERT_FALSE(copied.empty());
  auto copyRes =
      std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(copied));
  ASSERT_NE(copyRes, nullptr);
  EXPECT_NE(copyRes.get(), boxRes.get());
  EXPECT_EQ(copyRes->size(), PhVector3f(2.0f, 3.0f, 4.0f));

  rs.finalize();
}

// A move is the same asset somewhere else: the id stays, so every reference
// to it still holds, and the data file beside it goes along.
TEST(PhAssetServerTest, MoveAssetKeepsItsIdAndTakesItsData) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);
  const fs::path original = p.assets / "balloons.asset";
  const std::string id = as.findByPath(original.string())->id;
  const fs::path sub = p.assets / "sub";
  fs::create_directories(sub);

  const std::string moved = as.move(original.string(), sub.string());
  ASSERT_FALSE(moved.empty());
  EXPECT_TRUE(fs::equivalent(moved, sub / "balloons.asset"));
  EXPECT_FALSE(fs::exists(original));
  EXPECT_FALSE(fs::exists(p.assets / "balloons.xml"));
  EXPECT_TRUE(fs::exists(sub / "balloons.xml"));

  EXPECT_EQ(as.findByPath(original.string()), nullptr);
  const PhAsset *asset = as.findByPath(moved);
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->id, id);
  EXPECT_EQ(as.findById(id), asset);
  EXPECT_TRUE(fs::equivalent(PhAssetServer::resolveSource(*asset),
                             sub / "balloons.xml"));
}

// A folder takes what is in it along, and each asset's data is found at its
// new place -- the name it is stored under is rewritten, not just the folder.
TEST(PhAssetServerTest, MoveFolderCarriesItsAssets) {
  TempProject p;
  const fs::path modelDir = p.root / "external" / "model";
  fs::create_directories(modelDir / "data");
  std::FILE *h =
      std::fopen((modelDir / "data" / "nested.png").string().c_str(), "w");
  std::fputs("x", h);
  std::fclose(h);

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset(modelDir.string(), p.assets.string()).succeeded);
  const fs::path oldAsset = p.assets / "model" / "data" / "nested.asset";
  const std::string id = as.findByPath(oldAsset.string())->id;
  const fs::path sub = p.assets / "sub";
  fs::create_directories(sub);

  const std::string moved =
      as.move((p.assets / "model").string(), sub.string());
  ASSERT_FALSE(moved.empty());
  EXPECT_FALSE(fs::exists(p.assets / "model"));
  const fs::path newAsset = sub / "model" / "data" / "nested.asset";
  const PhAsset *asset = as.findByPath(newAsset.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->id, id);
  EXPECT_TRUE(fs::equivalent(PhAssetServer::resolveSource(*asset),
                             sub / "model" / "data" / "nested.png"));
  EXPECT_EQ(as.findByPath(oldAsset.string()), nullptr);
}

// A taken name is not renamed around: that would change what a script is
// imported by. Nothing moves, and both stay registered where they were.
TEST(PhAssetServerTest, MoveOntoATakenNameIsRefused) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);
  const fs::path sub = p.assets / "sub";
  fs::create_directories(sub);
  ASSERT_TRUE(as.importAsset(p.externalXml.string(), sub.string()).succeeded);

  EXPECT_TRUE(
      as.move((p.assets / "balloons.asset").string(), sub.string()).empty());
  EXPECT_TRUE(fs::exists(p.assets / "balloons.asset"));
  EXPECT_TRUE(fs::exists(p.assets / "balloons.xml"));
  EXPECT_NE(as.findByPath((p.assets / "balloons.asset").string()), nullptr);
}

// Renaming a folder is moving it in place: a project-owned file is named from
// the assets root ("assets://model/data/nested.png"), so the name every asset
// inside knows its data by has to follow, and the ids stay.
TEST(PhAssetServerTest, RenameFolderKeepsItsAssetsData) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  const fs::path modelDir = p.root / "external" / "model";
  fs::create_directories(modelDir / "data");
  std::FILE *h =
      std::fopen((modelDir / "data" / "nested.png").string().c_str(), "w");
  std::fputs("x", h);
  std::fclose(h);

  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(as.importAsset(modelDir.string(), p.assets.string()).succeeded);
  const std::string id =
      as.findByPath((p.assets / "model" / "data" / "nested.asset").string())
          ->id;

  ASSERT_TRUE(as.renameFolder((p.assets / "model").string(), "renamed"));
  const PhAsset *asset =
      as.findByPath((p.assets / "renamed" / "data" / "nested.asset").string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->id, id);
  EXPECT_TRUE(fs::exists(PhAssetServer::resolveSource(*asset)))
      << "the asset still names " << asset->source;
  EXPECT_TRUE(fs::equivalent(PhAssetServer::resolveSource(*asset),
                             p.assets / "renamed" / "data" / "nested.png"));
  EXPECT_EQ(
      as.findByPath((p.assets / "model" / "data" / "nested.asset").string()),
      nullptr);
}

TEST(PhAssetServerTest, MoveFolderIntoItselfIsRefused) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const fs::path folder = p.assets / "folder";
  fs::create_directories(folder / "inner");

  EXPECT_TRUE(as.move(folder.string(), (folder / "inner").string()).empty());
  EXPECT_TRUE(fs::exists(folder / "inner"));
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
    EXPECT_NE(as.findByPath(imported.assetPath), nullptr);
    // The producing importer is recorded so reimport can find it again.
    EXPECT_EQ(as.findByPath(imported.assetPath)->importer, "widget");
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
  const std::string originalId = as.findByPath(assetFile.string())->id;
  EXPECT_EQ(as.findByPath(assetFile.string())->importOptions, "scale = 2");

  ASSERT_TRUE(as.reimport(assetFile.string()));
  EXPECT_EQ(importer->runCount, 2);
  EXPECT_EQ(importer->lastOptions, "scale = 2"); // options replayed

  const PhAsset *after = as.findByPath(assetFile.string());
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->id, originalId); // references stay valid
  EXPECT_EQ(after->importer, "widget");
}

// Importing the same source again keeps the asset's id, and what is handed back
// to reveal is that id -- not the new one the importer made before it was
// found to be the same.
TEST(PhAssetImporterTest, ImportingTheSameSourceAgainHandsBackTheKeptId) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const fs::path source = writeFile(p.assets / "table.txt", "one");
  const PhImportResult first =
      as.importAsset(source.string(), p.assets.string());
  ASSERT_TRUE(first.succeeded);
  writeFile(p.assets / "table.txt", "two");
  const PhImportResult second =
      as.importAsset(source.string(), p.assets.string());
  ASSERT_TRUE(second.succeeded);
  EXPECT_EQ(second.mainAssetId, first.mainAssetId);
  EXPECT_EQ(as.findByPath((p.assets / "table.asset").string())->id,
            first.mainAssetId);
}

// An internally authored asset has no importer to replay.
namespace {

std::string firstLine(const fs::path &path) {
  std::string line;
  std::ifstream in(path);
  std::getline(in, line);
  return line;
}

// By their names in it.
std::set<std::string> filesIn(const fs::path &folder) {
  std::set<std::string> found;
  for (const auto &entry : fs::recursive_directory_iterator(folder))
    if (entry.is_regular_file())
      found.insert(entry.path().lexically_relative(folder).generic_string());
  return found;
}

} // namespace

// An import says what it would write over before it does, and can be told to
// leave it: a file of the same name, and an asset of another file with it.
TEST(PhAssetImporterTest, AnImportSaysWhatItWouldReplaceAndCanKeepIt) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const std::string dir = p.assets.string();
  const std::string first =
      writeFile(p.root / "a" / "mug.png", "first").string();
  const std::string second =
      writeFile(p.root / "b" / "mug.png", "second").string();
  const std::string model =
      writeFile(p.root / "a" / "mug.obj", "model").string();
  const auto names = [&](const std::string &source, PhAssetMode mode) {
    std::vector<std::string> found;
    for (const std::string &path : as.importWouldReplace(source, dir, mode))
      found.push_back(fs::path(path).filename().string());
    return found;
  };
  using Names = std::vector<std::string>;

  EXPECT_EQ(names(first, PhAssetMode::Copy), Names{});
  ASSERT_TRUE(as.importAsset(first, dir).succeeded);
  const std::string id = as.findByPath((p.assets / "mug.asset").string())->id;
  EXPECT_EQ(names(second, PhAssetMode::Copy), Names{"mug.png"});
  EXPECT_EQ(names(second, PhAssetMode::Reference), Names{"mug.asset"});
  EXPECT_EQ(names(model, PhAssetMode::Copy), Names{"mug.asset"});

  const PhImportResult copy = as.importBeside(second, dir);
  ASSERT_TRUE(copy.succeeded);
  EXPECT_EQ(fs::path(copy.path).filename(), "mug 1.asset");
  EXPECT_EQ(firstLine(p.assets / "mug 1.png"), "second");
  // The model keeps its file's name, as it does in an imported folder.
  const PhImportResult obj = as.importBeside(model, dir);
  ASSERT_TRUE(obj.succeeded);
  EXPECT_EQ(fs::path(obj.path).filename(), "mug.obj.asset");
  EXPECT_EQ(firstLine(p.assets / "mug.obj"), "model");
  const PhImportResult linked =
      as.importBeside(second, dir, PhAssetMode::Reference);
  ASSERT_TRUE(linked.succeeded);
  EXPECT_EQ(fs::path(linked.path).filename(), "mug.png.asset");

  EXPECT_EQ(firstLine(p.assets / "mug.png"), "first");
  EXPECT_EQ(as.findByPath((p.assets / "mug.asset").string())->id, id);

  // Replacing is still there for a newer version of the file: the same asset.
  ASSERT_TRUE(as.importAsset(second, dir).succeeded);
  EXPECT_EQ(firstLine(p.assets / "mug.png"), "second");
  EXPECT_EQ(as.findByPath((p.assets / "mug.asset").string())->id, id);
}

// A model comes with the files it is read with, where it looks for them, and
// two whose files are called the same do not take each other's.
TEST(PhAssetImporterTest, AModelBringsWhatItIsReadWith) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const std::string dir = p.assets.string();
  const auto lamp = [&](const char *in, const char *wood) {
    writeFile(p.root / in / "lamp one.bin", "numbers");
    writeFile(p.root / in / "textures" / "wood.png", wood);
    writeFile(p.root / in / "notes.txt", "not of the model");
    return writeFile(p.root / in / "lamp.gltf", R"({
      "asset": {"version": "2.0"},
      "buffers": [{"uri": "lamp%20one.bin", "byteLength": 7},
                  {"uri": "data:application/octet-stream;base64,AAAA",
                   "byteLength": 3}],
      "images": [{"uri": "textures/wood.png"}, {"uri": "textures/wood.png"},
                 {"uri": "gone.png"}, {"uri": "../shared.png"}]})")
        .string();
  };
  writeFile(p.root / "shared.png", "shared");
  const std::string first = lamp("a", "oak");
  const std::string second = lamp("b", "ash");
  EXPECT_TRUE(as.importWouldReplace(first, dir).empty());

  const PhImportResult one = as.importAsset(first, dir);
  ASSERT_TRUE(one.succeeded);
  EXPECT_EQ(fs::path(one.path), p.assets / "lamp" / "lamp.asset");
  EXPECT_NE(as.findByPath(one.path), nullptr);
  const std::set<std::string> files = {"lamp.asset", "lamp.gltf",
                                       "lamp one.bin", "textures/wood.png"};
  EXPECT_EQ(filesIn(p.assets), [&] {
    std::set<std::string> all;
    for (const std::string &file : files)
      all.insert("lamp/" + file);
    return all;
  }());

  EXPECT_EQ(as.importWouldReplace(second, dir).size(), 3u);
  const PhImportResult two = as.importBeside(second, dir);
  ASSERT_TRUE(two.succeeded);
  EXPECT_EQ(fs::path(two.path), p.assets / "lamp 1" / "lamp.asset");
  EXPECT_EQ(firstLine(p.assets / "lamp" / "textures" / "wood.png"), "oak");
  EXPECT_EQ(firstLine(p.assets / "lamp 1" / "textures" / "wood.png"), "ash");

  // Read again, it stays where it is.
  ASSERT_TRUE(as.reimport(one.path));
  EXPECT_EQ(filesIn(p.assets / "lamp"), files);
  // One that lies in the project in a folder of its name is not copied there.
  ASSERT_TRUE(as.importAsset((p.assets / "lamp" / "lamp.gltf").string(), dir)
                  .succeeded);
  EXPECT_EQ(filesIn(p.assets / "lamp"), files);
  EXPECT_NE(firstLine(p.assets / "lamp" / "lamp.gltf"), "");
  // Only pointed at, it has all of it where it lies.
  fs::create_directories(p.assets / "linked");
  ASSERT_TRUE(as.importAsset(second, (p.assets / "linked").string(),
                             PhAssetMode::Reference)
                  .succeeded);
  EXPECT_EQ(filesIn(p.assets / "linked"), std::set<std::string>{"lamp.asset"});
}

// Numbered files of a volume are one asset with a frame each, whichever of them
// is given, and also while there is no plugin that reads them.
TEST(PhAssetImporterTest, NumberedVolumesComeInAsOne) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const fs::path from = p.root / "incoming";
  for (const char *name :
       {"smoke.0001.vdb", "smoke.0002.vdb", "smoke.0003.vdb", "other.0001.vdb"})
    writeFile(from / name, name);
  const PhImportResult made =
      as.importAsset((from / "smoke.0002.vdb").string(), p.assets.string());
  ASSERT_TRUE(made.succeeded);
  EXPECT_EQ(fs::path(made.path), p.assets / "smoke" / "smoke.asset");
  const PhAsset *asset = as.findByPath(made.path);
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->typeName, "VolumeResource");
  EXPECT_TRUE(asset->source.ends_with("smoke/smoke.0001.vdb"));
  EXPECT_EQ(
      filesIn(p.assets),
      (std::set<std::string>{"smoke/smoke.asset", "smoke/smoke.0001.vdb",
                             "smoke/smoke.0002.vdb", "smoke/smoke.0003.vdb"}));
}

TEST(PhAssetImporterTest, AnObjBringsItsMaterialsAndTheirPictures) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  writeFile(p.root / "a" / "mug.mtl", "newmtl clay\nmap_Kd maps/clay.png\n");
  writeFile(p.root / "a" / "maps" / "clay.png", "\x89PNG\r\n\x1a\n and more");
  const std::string mug =
      writeFile(p.root / "a" / "mug.obj",
                "mtllib mug.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\n"
                "usemtl clay\nf 1 2 3\n")
          .string();
  ASSERT_TRUE(as.importAsset(mug, p.assets.string()).succeeded);
  EXPECT_TRUE(fs::exists(p.assets / "mug" / "mug.obj"));
  EXPECT_EQ(firstLine(p.assets / "mug" / "mug.mtl"), "newmtl clay");
  EXPECT_TRUE(fs::exists(p.assets / "mug" / "maps" / "clay.png"));
}

// What lies in the folder already is not in its own way.
TEST(PhAssetImporterTest, AFileImportedWhereItLiesStaysThere) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const std::string loose = writeFile(p.assets / "mug.png", "loose").string();
  EXPECT_TRUE(as.importWouldReplace(loose, p.assets.string()).empty());
  ASSERT_TRUE(as.importBeside(loose, p.assets.string()).succeeded);
  EXPECT_TRUE(as.importWouldReplace(loose, p.assets.string()).empty());
  ASSERT_TRUE(as.importBeside(loose, p.assets.string()).succeeded);
  EXPECT_FALSE(fs::exists(p.assets / "mug 1.png"));
  EXPECT_FALSE(fs::exists(p.assets / "mug.png.asset"));
}

TEST(PhAssetImporterTest, AFolderCanBeKeptApartFromOneOfItsName) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const std::string dir = p.assets.string();
  writeFile(p.root / "a" / "model" / "mug.png", "first");
  writeFile(p.root / "b" / "model" / "mug.png", "second");
  ASSERT_TRUE(as.importAsset((p.root / "a" / "model").string(), dir).succeeded);
  const std::string second = (p.root / "b" / "model").string();
  const auto there = as.importWouldReplace(second, dir);
  ASSERT_EQ(there.size(), 1u);
  EXPECT_EQ(fs::path(there.front()).filename(), "model");

  const PhImportResult made = as.importBeside(second, dir);
  ASSERT_TRUE(made.succeeded);
  EXPECT_EQ(fs::path(made.path).filename(), "model 1");
  EXPECT_EQ(firstLine(p.assets / "model" / "mug.png"), "first");
  EXPECT_EQ(firstLine(p.assets / "model 1" / "mug.png"), "second");
}

// Its importer would call it mug.asset, which is another asset by now.
TEST(PhAssetImporterTest, ReimportStaysWithTheAssetWhateverItsName) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  const std::string dir = p.assets.string();
  ASSERT_TRUE(
      as.importAsset(writeFile(p.root / "a" / "mug.png", "png").string(), dir)
          .succeeded);
  const PhImportResult obj =
      as.importBeside(writeFile(p.root / "a" / "mug.obj", "obj").string(), dir);
  ASSERT_TRUE(obj.succeeded);
  const std::string picture =
      as.findByPath((p.assets / "mug.asset").string())->id;

  ASSERT_TRUE(as.reimport(obj.path));
  ASSERT_NE(as.findByPath(obj.path), nullptr);
  EXPECT_EQ(as.findByPath(obj.path)->id, obj.mainAssetId);
  EXPECT_EQ(as.findByPath((p.assets / "mug.asset").string())->id, picture);
}

// One file of an imported folder is read again on its own: the others, and
// those of its name, stay as they are.
TEST(PhAssetImporterTest, WhatCameWithAFolderIsReimportable) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  writeFile(p.root / "a" / "model" / "mug.obj", "obj");
  writeFile(p.root / "a" / "model" / "mug.png", "png");
  writeFile(p.root / "a" / "model" / "maps" / "wood.png", "wood");
  ASSERT_TRUE(
      as.importAsset((p.root / "a" / "model").string(), p.assets.string())
          .succeeded);
  const fs::path folder = p.assets / "model";
  const auto filesOf = [&folder] {
    std::set<std::string> found;
    for (const auto &entry : fs::recursive_directory_iterator(folder))
      found.insert(entry.path().lexically_relative(folder).generic_string());
    return found;
  };
  const std::set<std::string> files = filesOf();
  const std::vector<std::string> paths = {
      (folder / "mug.asset").string(), (folder / "mug.png.asset").string(),
      (folder / "maps" / "wood.asset").string()};
  std::map<std::string, PhAsset> before;
  for (const std::string &path : paths) {
    ASSERT_NE(as.findByPath(path), nullptr) << path;
    ASSERT_TRUE(as.setOverride(path, "note", PhArchive(path)));
    PhAssetOrigin origin;
    origin.provider = "Site";
    origin.id = path;
    ASSERT_TRUE(as.setOrigin(path, origin));
    before[path] = *as.findByPath(path);
  }

  // Twice: it is found again after the first time too.
  for (int i = 0; i < 2; ++i)
    for (const std::string &path : paths)
      EXPECT_TRUE(as.reimport(path)) << path;
  for (const std::string &path : paths) {
    const PhAsset after = PhAsset::load(path);
    EXPECT_EQ(after.id, before[path].id);
    EXPECT_EQ(after.source, before[path].source);
    EXPECT_EQ(after.typeName, before[path].typeName);
    EXPECT_EQ(after.originalName, before[path].originalName);
    EXPECT_EQ(after.origin, before[path].origin);
    EXPECT_EQ(after.overrides.value("note", ""), path);
  }
  EXPECT_EQ(filesOf(), files);
  EXPECT_EQ(firstLine(folder / "mug.png"), "png");
}

TEST(PhAssetImporterTest, ReimportRejectsInternalAssets) {
  TempProject p;
  PhAssetServer as;
  as.initialize();

  const fs::path assetFile = p.assets / "clip.asset";
  ASSERT_TRUE(as.createAsset("ScriptResource", assetFile.string()));
  ASSERT_NE(as.findByPath(assetFile.string()), nullptr);
  EXPECT_TRUE(as.findByPath(assetFile.string())->importer.empty());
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
  const PhAsset *asset = as.findByPath(assetFile.string());
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->importer, "file");

  const std::string originalId = asset->id;
  EXPECT_TRUE(as.reimport(assetFile.string()));
  EXPECT_EQ(as.findByPath(assetFile.string())->id, originalId);
}

// --- Plugin assets are read-only ------------------------------------------
//
// A plugin update replaces its bundle, so anything edited there would vanish
// with it. Every mutating entry point goes through one gate; these check the
// gate rather than each caller's own path.

namespace {

// A bundle-shaped directory with one asset already in it, mounted read-only.
struct MountedPlugin {
  TempProject project;
  fs::path bundle;
  fs::path assets;
  fs::path assetFile;

  explicit MountedPlugin(PhAssetServer &server) {
    bundle = project.root / "plugins" / "Sample";
    assets = bundle / "assets";
    fs::create_directories(assets);

    // Written by hand: a plugin's assets are authored in its own repository,
    // not imported through the project.
    PhAsset asset;
    asset.id = "sample-asset-id";
    asset.typeName = "Resource";
    asset.mode = PhAssetMode::Copy;
    asset.source = "shape.xml";
    assetFile = assets / "shape.asset";
    asset.save(assetFile.string());

    std::FILE *f = std::fopen((assets / "shape.xml").string().c_str(), "w");
    std::fputs("<mujoco/>", f);
    std::fclose(f);

    server.mountPluginAssets("Sample", assets.string());
  }
};

} // namespace

TEST(PhPluginAssetTest, MountingRegistersTheAssetsAndMarksThemReadOnly) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);

  EXPECT_NE(as.findById("sample-asset-id"), nullptr);
  ASSERT_EQ(as.mounts().size(), 1u);
  EXPECT_EQ(as.mounts()[0].pluginId, "Sample");
  EXPECT_EQ(as.mounts()[0].prefix, "plugin://Sample/");

  EXPECT_FALSE(as.isWritable(plugin.assetFile.string()));
  // The project's own assets stay writable, and so does anywhere else.
  EXPECT_TRUE(as.isWritable(plugin.project.assets.string()));
}

TEST(PhPluginAssetTest, EveryMutatingCallIsRefused) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);

  const std::string assetFile = plugin.assetFile.string();
  const std::string dir = plugin.assets.string();

  EXPECT_FALSE(as.deleteAsset(assetFile));
  EXPECT_FALSE(as.renameAsset(assetFile, "renamed"));
  EXPECT_FALSE(as.reimport(assetFile));
  EXPECT_FALSE(
      as.createAsset("Resource", (plugin.assets / "new.asset").string()));
  EXPECT_FALSE(as.createFolder(dir, "new-folder"));
  EXPECT_FALSE(as.deleteFolder(dir));
  EXPECT_FALSE(as.renameFolder(dir, "renamed"));
  EXPECT_FALSE(
      as.importAsset(plugin.project.externalXml.string(), dir).succeeded);

  // Nothing moved on disk, and the asset is still registered.
  EXPECT_TRUE(fs::exists(plugin.assetFile));
  EXPECT_FALSE(fs::exists(plugin.assets / "new-folder"));
  EXPECT_NE(as.findById("sample-asset-id"), nullptr);
}

TEST(PhPluginAssetTest, UnmountingDropsOnlyThatPluginsAssets) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);
  ASSERT_TRUE(as.importAsset(plugin.project.externalXml.string(),
                             plugin.project.assets.string())
                  .succeeded);

  as.unmountPluginAssets("Sample");

  EXPECT_EQ(as.findById("sample-asset-id"), nullptr);
  EXPECT_TRUE(as.mounts().empty());
  // The project's own import survives, and its path is writable again.
  EXPECT_NE(as.findByPath((plugin.project.assets / "balloons.asset").string()),
            nullptr);
  EXPECT_TRUE(as.isWritable(plugin.assetFile.string()));
}

// Its plugin running on in a project that does not use it, a mount is set
// aside: nothing offers what is in it, and it all still loads.
TEST(PhPluginAssetTest, AMountSetAsideIsNotOfferedAndStillThere) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);
  ASSERT_TRUE(as.importAsset(plugin.project.externalXml.string(),
                             plugin.project.assets.string())
                  .succeeded);
  const std::string own = (plugin.project.assets / "balloons.asset").string();
  ASSERT_TRUE(as.isOffered(plugin.assetFile.string()));

  as.setPluginAssetsOffered("Sample", false);
  EXPECT_FALSE(as.isOffered(plugin.assetFile.string()));
  EXPECT_FALSE(as.mounts()[0].offered);
  EXPECT_NE(as.findById("sample-asset-id"), nullptr);
  // The project's own are not the mount's.
  EXPECT_TRUE(as.isOffered(own));

  as.setPluginAssetsOffered("Sample", true);
  EXPECT_TRUE(as.isOffered(plugin.assetFile.string()));
}

TEST(PhPluginAssetTest, PluginPrefixResolvesToTheBundle) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);
  PhFilePath::setPluginRoot("Sample", plugin.bundle);

  EXPECT_EQ(PhFilePath::resolve("plugin://Sample/assets/shape.xml"),
            plugin.assets / "shape.xml");
  EXPECT_TRUE(PhFilePath::hasVirtualPrefix("plugin://Sample/x"));

  // An id nobody loaded stays as written rather than resolving somewhere
  // arbitrary.
  PhFilePath::clearPluginRoot("Sample");
  EXPECT_EQ(PhFilePath::toUtf8(PhFilePath::resolve("plugin://Sample/x")),
            "plugin://Sample/x");
}

// A plugin's assets take no paste, the same as every other write into them.
TEST(PhPluginAssetTest, PasteIntoAPluginIsRefused) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);
  ASSERT_TRUE(as.importAsset(plugin.project.externalXml.string(),
                             plugin.project.assets.string())
                  .succeeded);

  EXPECT_TRUE(as.copy((plugin.project.assets / "balloons.asset").string(),
                      plugin.assets.string())
                  .empty());
  EXPECT_FALSE(fs::exists(plugin.assets / "balloons.asset"));
}

// Neither out of a plugin nor into one: a move writes on both sides.
TEST(PhPluginAssetTest, MoveIntoOrOutOfAPluginIsRefused) {
  PhAssetServer as;
  as.initialize();
  MountedPlugin plugin(as);
  ASSERT_TRUE(as.importAsset(plugin.project.externalXml.string(),
                             plugin.project.assets.string())
                  .succeeded);

  EXPECT_TRUE(as.move((plugin.project.assets / "balloons.asset").string(),
                      plugin.assets.string())
                  .empty());
  EXPECT_TRUE(as.move(plugin.assetFile.string(), plugin.project.assets.string())
                  .empty());
  EXPECT_TRUE(fs::exists(plugin.assetFile));
  EXPECT_TRUE(fs::exists(plugin.project.assets / "balloons.asset"));
}

// A script's source file has to follow its asset's name. Renaming only the
// .asset would leave the module id, the file watcher and any external editor
// pointing at a name that no longer exists.
TEST(PhAssetServerTest, RenameScriptAssetRenamesItsSourceFile) {
  TempProject p;
  PhAssetServer as;
  as.initialize();

  const fs::path assetFile = p.assets / "Spinner.asset";
  ASSERT_TRUE(as.createAsset("ScriptResource", assetFile.string(), ".py"));
  ASSERT_TRUE(fs::exists(p.assets / "Spinner.py"));

  ASSERT_TRUE(as.renameAsset(assetFile.string(), "Rotator"));

  EXPECT_TRUE(fs::exists(p.assets / "Rotator.asset"));
  EXPECT_TRUE(fs::exists(p.assets / "Rotator.py"))
      << "the script file kept its old name";
  EXPECT_FALSE(fs::exists(p.assets / "Spinner.py"));

  const PhAsset *renamed = as.findByPath((p.assets / "Rotator.asset").string());
  ASSERT_NE(renamed, nullptr);
  EXPECT_EQ(renamed->originalName, "Rotator");
  EXPECT_EQ(PhAssetServer::resolveSource(*renamed),
            (p.assets / "Rotator.py").string());
}

// With no language to run it (every script plugin turned off), a new script is
// refused rather than written as a file of some other kind that nothing opens.
TEST(PhAssetServerTest, NoLanguageMeansNoNewScript) {
  TempProject p;
  PhAssetServer as;
  as.initialize();

  PhTypeInfo *script = PhTypeRegistry::findType("ScriptResource");
  ASSERT_NE(script, nullptr);
  const std::string claimed = script->meta(PhMeta::Extensions);
  script->setMeta(PhMeta::Extensions, std::string());
  PhAssetTypes::invalidate();

  EXPECT_FALSE(
      as.createAsset("ScriptResource", (p.assets / "Spinner.asset").string()));
  EXPECT_FALSE(fs::exists(p.assets / "Spinner.txt"));
  EXPECT_FALSE(fs::exists(p.assets / "Spinner.asset"));

  script->setMeta(PhMeta::Extensions, claimed);
  PhAssetTypes::invalidate();
}

// The same rename, in a project whose path is not ASCII. Paths cross the
// std::filesystem boundary as UTF-8 here, and a project folder named in the
// user's own language is the normal case, not an edge one.
TEST(PhAssetServerTest, RenameScriptAssetInANonAsciiProjectPath) {
  const fs::path root =
      fs::temp_directory_path() /
      PhFilePath::fromUtf8(
          "ph_asset_test_\u65b0\u3057\u3044\u30d5\u30a9\u30eb\u30c0");
  fs::remove_all(root);
  const fs::path assets = root / "assets";
  fs::create_directories(assets);
  PhFilePath::setProjectRoot(root);

  PhAssetServer as;
  as.initialize();

  const fs::path assetFile = assets / "Spinner.asset";
  ASSERT_TRUE(
      as.createAsset("ScriptResource", PhFilePath::toUtf8(assetFile), ".py"));
  ASSERT_TRUE(fs::exists(assets / "Spinner.py"));

  ASSERT_TRUE(as.renameAsset(PhFilePath::toUtf8(assetFile), "Rotator"));
  EXPECT_TRUE(fs::exists(assets / "Rotator.py"))
      << "the script file kept its old name";

  fs::remove_all(root);
}

// The condition the editor is actually in: the asset is open, so a resource for
// it is alive and cached by id. The rename has to reach that object, or it goes
// on pointing at the old file and the next save writes it back under the old
// name -- which reads as the rename never having happened.
TEST(PhAssetServerTest, RenameUpdatesTheOpenResourcesSourcePath) {
  TempProject p;
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();

  const fs::path assetFile = p.assets / "Spinner.asset";
  ASSERT_TRUE(as.createAsset("ScriptResource", assetFile.string(), ".py"));

  auto opened = std::dynamic_pointer_cast<PhTextResource>(
      as.openAsset(assetFile.string()));
  ASSERT_NE(opened, nullptr);
  EXPECT_NE(opened->sourcePath().find("Spinner.py"), std::string::npos);

  ASSERT_TRUE(as.renameAsset(assetFile.string(), "Rotator"));

  // The same object, now pointing at the new file.
  EXPECT_NE(opened->sourcePath().find("Rotator.py"), std::string::npos)
      << "the open resource still points at " << opened->sourcePath();
  EXPECT_EQ(opened->sourcePath().find("Spinner.py"), std::string::npos);

  // Reopening hands back that same resource, not a second one.
  auto reopened = as.openAsset((p.assets / "Rotator.asset").string());
  EXPECT_EQ(reopened.get(), opened.get());

  rs.finalize();
}

// The same for a texture, whose Source Path the Property panel shows next to
// the name that was just changed.
TEST(PhAssetServerTest, RenameUpdatesTheOpenTexturesSourcePath) {
  TempProject p;
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();

  const fs::path png = p.root / "chart.png";
  auto image = PhImage::createSolid(2, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  ASSERT_TRUE(image && PhWriteImage(png.string(), *image));
  ASSERT_TRUE(as.importAsset(png.string(), p.assets.string()).succeeded);
  const fs::path assetFile = p.assets / "chart.asset";

  auto opened = std::dynamic_pointer_cast<PhImageTextureResource>(
      as.openAsset(assetFile.string()));
  ASSERT_NE(opened, nullptr);

  ASSERT_TRUE(as.renameAsset(assetFile.string(), "Test Chart"));
  EXPECT_NE(opened->sourcePath().find("Test Chart.png"), std::string::npos)
      << "the open texture still points at " << opened->sourcePath();

  rs.finalize();
}

// A container subresource is not a file. "<asset>#mesh:meshes/0" names a mesh
// published from inside a .glb, and nothing on disk answers to that path, so a
// rename has nothing to move. It used to walk the string as a path anyway, and
// since a rename creates its target's parent first, the failed attempt left an
// empty "<asset>#mesh:meshes" directory behind -- which then turned up in the
// asset browser as a folder nobody made.
TEST(PhAssetServerTest, RenamingAPathThatIsNotAnAssetLeavesNothingBehind) {
  TempProject p;
  PhAssetServer as;
  as.initialize();
  ASSERT_TRUE(
      as.importAsset(p.externalXml.string(), p.assets.string()).succeeded);

  const std::string subresource =
      (p.assets / "balloons.asset").string() + "#mesh:meshes/0";
  EXPECT_FALSE(as.renameAsset(subresource, "duckling"));
  EXPECT_FALSE(fs::exists(p.assets / "balloons.asset#mesh:meshes"))
      << "the failed rename created a directory";
  EXPECT_TRUE(fs::exists(p.assets / "balloons.asset")) << "the owner moved";
}

// An asset created in the project is written back as reflected .res data for
// every type. It used to be read back only for types that asked from their own
// loadSource, so a box mesh or a material saved correctly and reopened with its
// defaults -- nothing failed, and the file on disk was right.
TEST(PhAssetServerTest, InstanceAssetsReopenWithWhatWasSaved) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();

  const std::string box = (p.assets / "Box.asset").string();
  const std::string material = (p.assets / "Material.asset").string();
  ASSERT_TRUE(as.createAsset("BoxMesh3dResource", box));
  ASSERT_TRUE(as.createAsset("PbrMaterial3dResource", material));

  auto boxRes =
      std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  auto materialRes = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      as.openAsset(material));
  ASSERT_NE(boxRes, nullptr);
  ASSERT_NE(materialRes, nullptr);
  boxRes->setSize({2.0f, 3.0f, 4.0f});
  materialRes->setBaseMetalness(0.25f);
  ASSERT_TRUE(as.saveInstanceAsset(box));
  ASSERT_TRUE(as.saveInstanceAsset(material));

  const std::string boxId = as.findByPath(box)->id;
  const std::string materialId = as.findByPath(material)->id;
  boxRes.reset();
  materialRes.reset();
  rs.destroy(boxId);
  rs.destroy(materialId);

  boxRes = std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  materialRes = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      as.openAsset(material));
  ASSERT_NE(boxRes, nullptr);
  ASSERT_NE(materialRes, nullptr);
  EXPECT_EQ(boxRes->size(), PhVector3f(2.0f, 3.0f, 4.0f));
  EXPECT_FLOAT_EQ(materialRes->baseMetalness(), 0.25f);

  rs.finalize();
}

namespace {

// A red 2x2 PNG at `path`.
bool writePng(const fs::path &path) {
  auto image = PhImage::createSolid(2, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  return image && PhWriteImage(path.string(), *image);
}

// An asset server and resource server as a fresh run of the editor has them:
// nothing open, the project's .asset files read from disk.
struct Session {
  PhResourceServer rs;
  PhAssetServer as;
  explicit Session(const fs::path &assets) {
    rs.initialize();
    as.setResourceServer(&rs);
    as.initialize();
    as.scanDirectory(assets.string());
  }
  ~Session() { rs.finalize(); }
};

// Reads its file on a loading thread and takes its time over it, the file open
// all the while: a big picture on a slow disk.
class SlowResource : public PhResource {
public:
  std::string path;
  std::string content;
  std::atomic<bool> reading{false};

  bool loadSource(const std::string &source) override {
    path = source;
    return true;
  }
  void sourceMoved(const std::string &newPath) override { path = newPath; }
  bool loadsInBackground() const override { return true; }

protected:
  void onLoad() override {
    std::ifstream in(PhFilePath::resolve(path), std::ios::binary);
    reading = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    std::getline(in, content);
  }
};

PH_REGISTRATION {
  PhType<SlowResource>("TestSlowResource").constructor<>().base<PhResource>();
}

// A project with one such asset in assets/in, opened: `name`.asset beside its
// data, `name`.slow.
struct SlowProject : TempProject {
  fs::path dir = assets / "in";
  std::unique_ptr<Session> session;
  std::shared_ptr<SlowResource> resource;

  explicit SlowProject(bool untilItReads = true) {
    PhFilePath::setAssetsRoot(assets.string());
    fs::create_directories(dir);
    std::ofstream(dir / "Slow.slow") << "all of it";
    PhAsset asset;
    asset.id = PhAsset::generateId();
    asset.typeName = "TestSlowResource";
    asset.originalName = "Slow";
    asset.source = "assets://in/Slow.slow";
    EXPECT_TRUE(asset.save((dir / "Slow.asset").string()));
    session = std::make_unique<Session>(assets);
    resource = std::dynamic_pointer_cast<SlowResource>(
        session->as.openAsset((dir / "Slow.asset").string()));
    while (untilItReads && resource && !resource->reading)
      std::this_thread::yield();
  }
  // It has what its file holds, wherever the file went meanwhile.
  void expectRead() const {
    ASSERT_NE(resource, nullptr);
    EXPECT_TRUE(resource->waitLoaded(std::chrono::seconds(5)));
    EXPECT_EQ(resource->content, "all of it");
  }
};

} // namespace

// Windows moves no file something is reading. An asset still loading is waited
// for: its data goes with it, whatever is done to it.
TEST(PhAssetWhileLoadingTest, ARenameTakesTheData) {
  for (const bool reading : {true, false}) {
    SlowProject p(reading);
    ASSERT_NE(p.resource, nullptr);
    ASSERT_TRUE(
        p.session->as.renameAsset((p.dir / "Slow.asset").string(), "Other"));
    EXPECT_TRUE(fs::exists(p.dir / "Other.asset"));
    EXPECT_TRUE(fs::exists(p.dir / "Other.slow"));
    EXPECT_FALSE(fs::exists(p.dir / "Slow.slow"));
    p.expectRead();
  }
}

// Other loads may keep the loading threads busy: one that gets its turn just as
// the file went waits to hear where to.
TEST(PhAssetWhileLoadingTest, WhatIsStillToLoadIsReadWhereItWent) {
  for (const bool folder : {false, true}) {
    SlowProject p;
    p.expectRead();
    auto &rs = p.session->rs;
    p.resource->unload();
    p.resource->content.clear();
    // Not where it was: looking opens that, and Windows moves no folder with
    // anything open in it.
    const fs::path to =
        folder ? p.assets / "out" / "Slow.slow" : p.dir / "Other.slow";
    for (int i = 0; i < 64; ++i)
      rs.runInBackground([to] {
        std::error_code ec;
        const auto end =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!fs::exists(to, ec) && std::chrono::steady_clock::now() < end)
          std::this_thread::yield();
      });
    rs.loadInBackground(p.resource->id());
    if (folder)
      EXPECT_TRUE(p.session->as.renameFolder(p.dir.string(), "out"));
    else
      EXPECT_TRUE(
          p.session->as.renameAsset((p.dir / "Slow.asset").string(), "Other"));
    p.expectRead();
  }
}

TEST(PhAssetWhileLoadingTest, AMoveTakesTheData) {
  SlowProject p;
  ASSERT_NE(p.resource, nullptr);
  EXPECT_FALSE(
      p.session->as.move((p.dir / "Slow.asset").string(), p.assets.string())
          .empty());
  EXPECT_TRUE(fs::exists(p.assets / "Slow.asset"));
  EXPECT_TRUE(fs::exists(p.assets / "Slow.slow"));
  p.expectRead();
}

TEST(PhAssetWhileLoadingTest, AFolderIsRenamed) {
  SlowProject p;
  ASSERT_NE(p.resource, nullptr);
  EXPECT_TRUE(p.session->as.renameFolder(p.dir.string(), "out"));
  EXPECT_TRUE(fs::exists(p.assets / "out" / "Slow.slow"));
  p.expectRead();
}

TEST(PhAssetWhileLoadingTest, ADeleteTakesTheData) {
  SlowProject p;
  ASSERT_NE(p.resource, nullptr);
  EXPECT_TRUE(p.session->as.deleteAsset((p.dir / "Slow.asset").string()));
  EXPECT_FALSE(fs::exists(p.dir / "Slow.asset"));
  EXPECT_FALSE(fs::exists(p.dir / "Slow.slow")) << "left without its asset";
}

// A new asset writes over nothing: not over an asset of its name, nor over a
// file of its own format that lies there without one.
TEST(PhAssetServerTest, ANewAssetWritesOverNothing) {
  const std::pair<const char *, const char *> kinds[] = {
      {"BoxMesh3dResource", "New.res"},
      {"TextResource", "New.txt"},
      {"Scene3d", "New.scene"},
      {"BoxMesh3dResource", "New.asset"}};
  for (const auto &[type, taken] : kinds) {
    TempProject p;
    PhAssetServer as;
    as.initialize();
    std::ofstream(p.assets / taken) << "somebody else's";
    EXPECT_FALSE(as.createAsset(type, (p.assets / "New.asset").string()))
        << taken;
    std::string kept;
    std::ifstream in(p.assets / taken);
    std::getline(in, kept);
    EXPECT_EQ(kept, "somebody else's") << taken;
  }
}

// The names offered are ones that go through: free of the data file too, but
// not of a file of some other format.
TEST(PhAssetServerTest, AFreeNameIsFreeForTheDataToo) {
  SlowProject p;
  p.expectRead();
  PhAssetServer &as = p.session->as;
  const std::string dir = p.dir.string();
  const std::string slow = (p.dir / "Slow.asset").string();
  std::ofstream(p.dir / "New.res") << "x";
  std::ofstream(p.dir / "New 1.asset") << "x";
  std::ofstream(p.dir / "Other.slow") << "x";

  EXPECT_EQ(as.uniqueNewAssetName("BoxMesh3dResource", dir, "New"), "New 2");
  EXPECT_TRUE(
      as.createAsset("BoxMesh3dResource", (p.dir / "New 2.asset").string()));
  EXPECT_EQ(as.uniqueNewAssetName("Scene3d", dir, "New"), "New");

  EXPECT_EQ(as.uniqueAssetBaseName(dir, "Slow", slow), "Slow");
  EXPECT_EQ(as.uniqueAssetBaseName(dir, "Other", slow), "Other 1");
  EXPECT_TRUE(as.renameAsset(slow, "Other 1"));
}

// What is already under the new name -- an asset, or a data file of another
// asset or of none -- is not written over: it would be gone for good.
TEST(PhAssetServerTest, ARenameOntoATakenNameIsRefused) {
  for (const char *taken : {"Other.slow", "Other.asset"}) {
    SlowProject p;
    p.expectRead();
    std::ofstream(p.dir / taken) << "somebody else's";
    EXPECT_FALSE(
        p.session->as.renameAsset((p.dir / "Slow.asset").string(), "Other"))
        << taken;
    std::string kept;
    std::ifstream in(p.dir / taken);
    std::getline(in, kept);
    EXPECT_EQ(kept, "somebody else's") << taken;
    EXPECT_TRUE(fs::exists(p.dir / "Slow.asset")) << taken;
    EXPECT_TRUE(fs::exists(p.dir / "Slow.slow")) << taken;
  }
}

// On a file system that ignores case, the file found under the new name is the
// asset's own.
TEST(PhAssetServerTest, ARenameMayChangeOnlyTheCase) {
  SlowProject p;
  p.expectRead();
  ASSERT_TRUE(
      p.session->as.renameAsset((p.dir / "Slow.asset").string(), "SLOW"));
  std::vector<std::string> names;
  for (const auto &entry : fs::directory_iterator(p.dir))
    names.push_back(entry.path().filename().string());
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{"SLOW.asset", "SLOW.slow"}));
}

// A rename that cannot be done whole is not done: neither the asset nor its
// data is left under a name of its own.
TEST(PhAssetServerTest, ARenameIsWholeOrNotAtAll) {
  for (const char *inTheWay : {"Other.slow", "Other.asset"}) {
    SlowProject p;
    p.expectRead();
    // No file replaces a folder with something in it.
    fs::create_directories(p.dir / inTheWay / "full");
    const std::string asset = (p.dir / "Slow.asset").string();
    EXPECT_FALSE(p.session->as.renameAsset(asset, "Other")) << inTheWay;
    EXPECT_TRUE(fs::exists(p.dir / "Slow.asset")) << inTheWay;
    EXPECT_TRUE(fs::exists(p.dir / "Slow.slow")) << inTheWay;
    const PhAsset *known = p.session->as.findByPath(asset);
    ASSERT_NE(known, nullptr) << inTheWay;
    EXPECT_EQ(known->originalName, "Slow") << inTheWay;
    EXPECT_EQ(PhAsset::load(asset).source, "assets://in/Slow.slow") << inTheWay;
  }
}

// An imported resource is rebuilt from its file every time it opens, so what
// was changed on it has to be kept somewhere else -- the .asset, as what
// differs from the file. It used to be kept nowhere: the property panel took
// the edit, and the next run opened the texture exactly as the file said.
TEST(PhAssetOverridesTest, AnImportedTextureReopensWithItsEdits) {
  TempProject p;
  const fs::path png = p.root / "label.png";
  ASSERT_TRUE(writePng(png));
  const fs::path assetFile = p.assets / "label.asset";
  {
    Session first(p.assets);
    ASSERT_TRUE(
        first.as.importAsset(png.string(), p.assets.string()).succeeded);
    auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
        first.as.openAsset(assetFile.string()));
    ASSERT_NE(texture, nullptr);
    // A picture is read on a loading thread; it is edited once it is there.
    ASSERT_TRUE(texture->waitLoaded(std::chrono::seconds(5)));
    texture->setWrapV(PhTextureWrap::ClampToEdge);
    first.as.saveAssets();
  }

  // Only the edit is written, not everything the file already says.
  const PhAsset written = PhAsset::load(assetFile.string());
  ASSERT_TRUE(written.overrides.isObject());
  EXPECT_EQ(written.overrides.size(), 1u);
  ASSERT_NE(written.overrides.find("wrapV"), nullptr);
  EXPECT_EQ(written.overrides.find("wrapV")->asString(), "ClampToEdge");

  Session second(p.assets);
  auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      second.as.openAsset(assetFile.string()));
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(texture->wrapV(), PhTextureWrap::ClampToEdge);
  EXPECT_EQ(texture->wrapU(), PhTextureWrap::Repeat);

  // Putting it back is no longer an edit.
  texture->setWrapV(PhTextureWrap::Repeat);
  second.as.saveAssets();
  EXPECT_TRUE(PhAsset::load(assetFile.string()).overrides.isNull());
}

// It is known before the file is first read, so that is done once.
TEST(PhAssetOverridesTest, AnImportedTextureReopensInItsColourSpace) {
  TempProject p;
  const fs::path png = p.root / "log.png";
  ASSERT_TRUE(writePng(png));
  const fs::path assetFile = p.assets / "log.asset";
  {
    Session first(p.assets);
    ASSERT_TRUE(
        first.as.importAsset(png.string(), p.assets.string()).succeeded);
    auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
        first.as.openAsset(assetFile.string()));
    ASSERT_NE(texture, nullptr);
    ASSERT_TRUE(texture->waitLoaded(std::chrono::seconds(5)));
    texture->setColorSpace("ARRI LogC4");
    first.as.saveAssets();
  }
  const PhAsset written = PhAsset::load(assetFile.string());
  EXPECT_EQ(written.overrides.size(), 1u);
  ASSERT_NE(written.overrides.find("colorSpace"), nullptr);
  EXPECT_EQ(written.overrides.find("colorSpace")->asString(), "ARRI LogC4");

  Session second(p.assets);
  auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      second.as.openAsset(assetFile.string()));
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(texture->colorSpace(), "ARRI LogC4");
}

// Notes written in the Piano Roll are the asset's: the MIDI file it was made of
// stays as it is, and one made with no file has them as well.
TEST(PhAssetOverridesTest, AMidiFileReopensWithTheNotesWrittenInIt) {
  TempProject p;
  PhNoteClip clip;
  clip.notes = {{0.0, 1.0, 60, 1.0f, 1, 0}};
  clip.length = 4.0;
  const fs::path mid = p.root / "tune.mid";
  const std::vector<uint8_t> bytes = phWriteMidiFile(clip);
  std::ofstream(mid, std::ios::binary)
      .write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  clip.notes.push_back({1.0 / 3.0, 1.0, 64, 0.3f, 1, 0});
  const std::string own = phWriteNoteText(clip);
  const fs::path imported = p.assets / "tune.asset";
  const fs::path made = p.assets / "blank.asset";
  const auto open = [](Session &session, const fs::path &path) {
    auto resource = std::dynamic_pointer_cast<PhNoteClipResource>(
        session.as.openAsset(path.string()));
    if (resource)
      resource->load();
    return resource;
  };
  {
    Session first(p.assets);
    ASSERT_TRUE(
        first.as.importAsset(mid.string(), p.assets.string()).succeeded);
    ASSERT_TRUE(first.as.createAsset("NoteClipResource", made.string()));
    const auto tune = open(first, imported);
    const auto blank = open(first, made);
    ASSERT_NE(tune, nullptr);
    ASSERT_NE(blank, nullptr);
    EXPECT_EQ(tune->noteCount(), 1);
    EXPECT_EQ(blank->noteCount(), 0);
    tune->setNotes(own);
    blank->setNotes(own);
    first.as.saveAssets();
  }
  {
    Session second(p.assets);
    const auto tune = open(second, imported);
    const auto blank = open(second, made);
    ASSERT_NE(tune, nullptr);
    ASSERT_NE(blank, nullptr);
    EXPECT_EQ(tune->notes(), own);
    EXPECT_EQ(tune->noteCount(), 2);
    EXPECT_EQ(blank->noteCount(), 2);
    tune->setNotes("");
    EXPECT_EQ(tune->noteCount(), 1);
    second.as.saveAssets();
  }
  Session third(p.assets);
  const auto tune = open(third, imported);
  ASSERT_NE(tune, nullptr);
  EXPECT_EQ(tune->noteCount(), 1);
}

// The same for what a model publishes, keyed by the subresource's local id.
// Opening and saving without touching anything writes nothing: a material
// refers to its texture by id, and that must not read as a change.
TEST(PhAssetOverridesTest, AModelsTexturesReopenWithTheirEdits) {
  TempProject p;
  const fs::path dir = p.root / "external";
  ASSERT_TRUE(writePng(dir / "label.png"));
  const fs::path gltf = dir / "sign.gltf";
  {
    std::FILE *f = std::fopen(gltf.string().c_str(), "w");
    std::fputs(R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
  "textures": [{"source": 0}],
  "images": [{"uri": "label.png"}]
})",
               f);
    std::fclose(f);
  }
  const fs::path assetFile = p.assets / "sign.asset";
  {
    Session first(p.assets);
    ASSERT_TRUE(first.as
                    .importAsset(gltf.string(), p.assets.string(),
                                 PhAssetMode::Reference)
                    .succeeded);
    auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        first.as.openAsset(assetFile.string()));
    ASSERT_NE(model, nullptr);
    ASSERT_NE(model->findTexture("textures/0"), nullptr);

    first.as.saveAssets();
    const PhAsset untouched = PhAsset::load(assetFile.string());
    EXPECT_EQ(untouched.overrides.size(), 1u);
    EXPECT_TRUE(untouched.overrides.value("foldEmptyNodes", false))
        << "what a model that comes in starts with";
    EXPECT_TRUE(untouched.subresourceOverrides.isNull())
        << "opening the model recorded an edit nobody made";

    // Said otherwise, it stays so however often its file comes in.
    model->setFoldEmptyNodes(false);
    first.as.saveAssets();
    EXPECT_TRUE(PhAsset::load(assetFile.string()).overrides.isNull());
    ASSERT_TRUE(first.as.reimport(assetFile.string()));
    ASSERT_TRUE(first.as
                    .importAsset(gltf.string(), p.assets.string(),
                                 PhAssetMode::Reference)
                    .succeeded);
    EXPECT_TRUE(PhAsset::load(assetFile.string()).overrides.isNull());

    model->findTexture("textures/0")->setWrapU(PhTextureWrap::ClampToEdge);
    first.as.saveAssets();
  }

  const PhAsset written = PhAsset::load(assetFile.string());
  const PhArchive *texture =
      written.subresourceOverrides.find("tex:textures/0");
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(texture->size(), 1u);
  EXPECT_EQ(written.subresourceOverrides.size(), 1u);

  Session second(p.assets);
  auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      second.as.openAsset(assetFile.string()));
  ASSERT_NE(model, nullptr);
  ASSERT_NE(model->findTexture("textures/0"), nullptr);
  EXPECT_EQ(model->findTexture("textures/0")->wrapU(),
            PhTextureWrap::ClampToEdge);
}

// A file has its tables after its plain values, which is not the order the
// properties are in: opened again, nothing is to be saved.
TEST(PhAssetOverridesTest, AFilesOrderIsNotAnEdit) {
  TempProject p;
  const fs::path source = writeFile(p.root / "external" / "leaf.obj",
                                    "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
  std::string asset;
  {
    Session first(p.assets);
    const auto imported =
        first.as.importAsset(source.string(), p.assets.string());
    ASSERT_TRUE(imported.succeeded);
    asset = imported.path;
    auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        first.as.openAsset(asset));
    ASSERT_NE(model, nullptr);
    model->setVariants({{"kind", PhVariant(std::string("dry"))}});
    first.as.saveAssets();
    EXPECT_FALSE(first.as.isAssetModified(asset));
  }
  ASSERT_EQ(PhAsset::load(asset).overrides.size(), 2u);
  Session second(p.assets);
  auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      second.as.openAsset(asset));
  ASSERT_NE(model, nullptr);
  EXPECT_EQ(model->variants().size(), 1u);
  EXPECT_FALSE(second.as.isAssetModified(asset));
  model->setVariants({{"kind", PhVariant(std::string("green"))}});
  EXPECT_TRUE(second.as.isAssetModified(asset));
}

// Another variant of a model says other things of the same parts, and has not
// all of them. Only what was done to them by hand is an edit.
TEST(PhAssetOverridesTest, PartsKeepTheirEditsWhenTheirModelChanges) {
  TempProject p;
  const fs::path gltf = p.root / "external" / "tri.gltf";
  std::ofstream(gltf) << R"({
  "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
  "materials": [{"pbrMetallicRoughness": {"roughnessFactor": 0.5}}]
})";
  const std::string asset = (p.assets / "tri.asset").string();
  const std::string part = "mat:materials/0";
  Session session(p.assets);
  ASSERT_TRUE(
      session.as
          .importAsset(gltf.string(), p.assets.string(), PhAssetMode::Reference)
          .succeeded);
  auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      session.as.openAsset(asset));
  ASSERT_NE(model, nullptr);
  const auto paint = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model->findMaterial("materials/0"));
  ASSERT_NE(paint, nullptr);
  paint->setBaseMetalness(0.75f);

  const auto added = std::make_shared<PhPbrMaterial3dResource>();
  session.as.changeParts(*model, [&] {
    EXPECT_FLOAT_EQ(paint->baseMetalness(), 1.0f) << "as the file made it";
    paint->setSpecularRoughness(0.25f);
    model->addResource("mat:other", "Other", "PbrMaterial3dResource", added);
  });
  EXPECT_FLOAT_EQ(paint->baseMetalness(), 0.75f);
  EXPECT_FLOAT_EQ(paint->specularRoughness(), 0.25f);
  EXPECT_NE(session.rs.findById(model->id() + "#mat:other"), nullptr);
  session.as.saveAssets();
  PhArchive written = PhAsset::load(asset).subresourceOverrides;
  EXPECT_EQ(written.size(), 1u) << written.toJson();
  ASSERT_NE(written.find(part), nullptr);
  EXPECT_EQ(written.find(part)->size(), 1u) << written.toJson();

  // Gone, it is saved with its edit, and has it when it is back.
  paint->setBaseMetalness(0.5f);
  session.as.changeParts(*model, [&] { model->clearResources(); });
  EXPECT_TRUE(session.as.isAssetModified(asset));
  session.as.saveAssets();
  written = PhAsset::load(asset).subresourceOverrides;
  ASSERT_NE(written.find(part), nullptr);
  EXPECT_FLOAT_EQ(paint->baseMetalness(), 1.0f);
  session.as.changeParts(*model, [&] {
    model->addResource(part, "Paint", "PbrMaterial3dResource", paint);
  });
  EXPECT_FLOAT_EQ(paint->baseMetalness(), 0.5f);
  EXPECT_FALSE(session.as.isAssetModified(asset));
}

// Renaming moves the file, and the open texture follows it. Where the file is
// now is not an edit, so it must not be written as one -- a recorded path
// would point at the old name after the next rename.
TEST(PhAssetOverridesTest, ARenameIsNotRecordedAsAnEdit) {
  TempProject p;
  const fs::path png = p.root / "chart.png";
  ASSERT_TRUE(writePng(png));
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(png.string(), p.assets.string()).succeeded);
  ASSERT_NE(session.as.openAsset((p.assets / "chart.asset").string()), nullptr);

  ASSERT_TRUE(
      session.as.renameAsset((p.assets / "chart.asset").string(), "Chart"));
  session.as.saveAssets();
  EXPECT_TRUE(
      PhAsset::load((p.assets / "Chart.asset").string()).overrides.isNull());
}

// Moving into another folder is the same as a rename for the open texture.
TEST(PhAssetOverridesTest, AMoveIsNotRecordedAsAnEdit) {
  TempProject p;
  const fs::path png = p.root / "chart.png";
  ASSERT_TRUE(writePng(png));
  fs::create_directories(p.assets / "charts");
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(png.string(), p.assets.string()).succeeded);
  ASSERT_NE(session.as.openAsset((p.assets / "chart.asset").string()), nullptr);

  const std::string moved = session.as.move((p.assets / "chart.asset").string(),
                                            (p.assets / "charts").string());
  ASSERT_FALSE(moved.empty());
  session.as.saveAssets();
  EXPECT_TRUE(PhAsset::load(moved).overrides.isNull());
}

// Reimporting rewrites the .asset from what the importer says. The edits are
// the user's, not the importer's, so they carry over with the id.
TEST(PhAssetOverridesTest, ReimportKeepsTheEdits) {
  TempProject p;
  const fs::path png = p.root / "label.png";
  ASSERT_TRUE(writePng(png));
  const fs::path assetFile = p.assets / "label.asset";
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(png.string(), p.assets.string()).succeeded);
  auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      session.as.openAsset(assetFile.string()));
  ASSERT_NE(texture, nullptr);
  // A picture is read on a loading thread; an edit made before it is there
  // races the load.
  ASSERT_TRUE(texture->waitLoaded(std::chrono::seconds(5)));
  texture->setMagFilter(PhTextureFilter::Nearest);
  session.as.saveAssets();
  const PhArchive saved = PhAsset::load(assetFile.string()).overrides;
  ASSERT_NE(saved.find("magFilter"), nullptr) << saved.toJson();
  ASSERT_EQ(saved.find("magFilter")->asString(), "Nearest") << saved.toJson();

  ASSERT_TRUE(session.as.reimport(assetFile.string()));
  const PhArchive kept = PhAsset::load(assetFile.string()).overrides;
  ASSERT_NE(kept.find("magFilter"), nullptr) << kept.toJson();
  EXPECT_EQ(kept.find("magFilter")->asString(), "Nearest") << kept.toJson();
}

// What a scene shows of it is the file as it is now, and what was changed on it
// by hand, saved or not, still is.
TEST(PhAssetOverridesTest, WhatIsOpenIsReadAgainByAReimport) {
  TempProject p;
  const fs::path png = p.root / "label.png";
  const auto paint = [](const fs::path &path, int width) {
    return PhWriteImage(
        path.string(),
        *PhImage::createSolid(width, 4, PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  };
  ASSERT_TRUE(paint(png, 8));
  const std::string asset = (p.assets / "label.asset").string();
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(png.string(), p.assets.string()).succeeded);
  const auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      session.as.openAsset(asset));
  ASSERT_NE(texture, nullptr);
  ASSERT_TRUE(texture->waitLoaded(std::chrono::seconds(5)));
  ASSERT_EQ(texture->image()->width(), 8);
  texture->setMagFilter(PhTextureFilter::Nearest);

  ASSERT_TRUE(paint(p.assets / "label.png", 16));
  EXPECT_TRUE(session.as.isReimportable(asset));
  ASSERT_TRUE(session.as.reimport(asset));
  session.rs.processQueuedReloads();
  ASSERT_TRUE(session.rs.waitForLoads(std::chrono::seconds(5)));
  EXPECT_EQ(session.as.openAsset(asset), texture);
  EXPECT_EQ(texture->image()->width(), 16);
  EXPECT_EQ(texture->magFilter(), PhTextureFilter::Nearest);
}

// A text is edited as a whole: reading it again would lose what is not saved.
TEST(PhAssetOverridesTest, AReimportLeavesAnOpenTextAsItIsEdited) {
  TempProject p;
  const fs::path file = p.root / "external" / "notes.txt";
  std::ofstream(file) << "from the file";
  const std::string asset = (p.assets / "notes.asset").string();
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(file.string(), p.assets.string()).succeeded);
  const auto text =
      std::dynamic_pointer_cast<PhTextResource>(session.as.openAsset(asset));
  ASSERT_NE(text, nullptr);
  text->setText("not saved yet");

  EXPECT_FALSE(session.as.isReimportable(asset)) << "nothing to offer";
  EXPECT_TRUE(session.as.reimport(asset));
  session.rs.processQueuedReloads();
  EXPECT_EQ(text->text(), "not saved yet");

  const std::string made = (p.assets / "made.asset").string();
  ASSERT_TRUE(session.as.createAsset("PbrMaterial3dResource", made));
  EXPECT_FALSE(session.as.isReimportable(made));
}

// ── Whether an asset needs saving ───────────────────────────────────────────

// Asked of the asset -- would saving it write anything? -- not of what was done
// to it: a value put back is no edit, and a save leaves nothing to save.
TEST(PhAssetSaveStateTest, AnInstanceAssetNeedsSavingUntilItIsSaved) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();

  const std::string box = (p.assets / "Box.asset").string();
  ASSERT_TRUE(as.createAsset("BoxMesh3dResource", box));
  auto res = std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  ASSERT_NE(res, nullptr);
  EXPECT_FALSE(as.isAssetModified(box)) << "just opened";

  const PhVector3f original = res->size();
  res->setSize({2.0f, 3.0f, 4.0f});
  EXPECT_TRUE(as.isAssetModified(box));
  EXPECT_EQ(as.modifiedAssets(),
            std::vector<std::string>{fs::canonical(box).string()});
  res->setSize(original);
  EXPECT_FALSE(as.isAssetModified(box)) << "put back";

  res->setSize({2.0f, 3.0f, 4.0f});
  ASSERT_TRUE(as.saveInstanceAsset(box));
  EXPECT_FALSE(as.isAssetModified(box)) << "saved";

  // Read back, it is what was written.
  const std::string id = as.findByPath(box)->id;
  res.reset();
  rs.destroy(id);
  ASSERT_NE(as.openAsset(box), nullptr);
  EXPECT_FALSE(as.isAssetModified(box)) << "reopened";
  rs.finalize();
}

// Another project opened (PhEngine::load): the last one's assets are not this
// one's to save. Kept, an edited instance asset's data (assets://Box.res) was
// written into the new project's folder.
TEST(PhAssetSaveStateTest, TheLastProjectsAssetsAreNotSavedIntoTheNext) {
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();
  MountedPlugin plugin(as);
  TempProject first;
  PhFilePath::setAssetsRoot(first.assets.string());

  const std::string box = (first.assets / "Box.asset").string();
  ASSERT_TRUE(as.createAsset("BoxMesh3dResource", box));
  auto res = std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  ASSERT_NE(res, nullptr);
  res->setSize({2.0f, 3.0f, 4.0f});
  ASSERT_TRUE(as.isAssetModified(box));

  TempProject second;
  PhFilePath::setAssetsRoot(second.assets.string());
  as.unloadProjectAssets();
  as.scanDirectory(second.assets.string());

  EXPECT_EQ(as.findByPath(box), nullptr);
  EXPECT_TRUE(as.modifiedAssets().empty());
  as.saveAssets();
  EXPECT_TRUE(fs::is_empty(second.assets)) << "nothing of the first here";
  EXPECT_NE(as.findById("sample-asset-id"), nullptr) << "a plugin's stay";
  res.reset();
  rs.finalize();
}

// An imported one is saved as overrides: it needs saving while what was done
// to it differs from what its .asset keeps -- taking an edit back included.
TEST(PhAssetSaveStateTest, AnImportedAssetNeedsSavingUntilItsOverridesAre) {
  TempProject p;
  const fs::path png = p.root / "label.png";
  ASSERT_TRUE(writePng(png));
  const std::string assetFile = (p.assets / "label.asset").string();
  Session session(p.assets);
  ASSERT_TRUE(
      session.as.importAsset(png.string(), p.assets.string()).succeeded);
  auto texture = std::dynamic_pointer_cast<PhImageTextureResource>(
      session.as.openAsset(assetFile));
  ASSERT_NE(texture, nullptr);
  ASSERT_TRUE(texture->waitLoaded(std::chrono::seconds(5)));
  EXPECT_FALSE(session.as.isAssetModified(assetFile)) << "just opened";

  texture->setWrapV(PhTextureWrap::ClampToEdge);
  EXPECT_TRUE(session.as.isAssetModified(assetFile));
  session.as.saveAssets();
  EXPECT_FALSE(session.as.isAssetModified(assetFile)) << "saved";

  texture->setWrapV(PhTextureWrap::Repeat);
  EXPECT_TRUE(session.as.isAssetModified(assetFile))
      << "the .asset still says ClampToEdge";
  session.as.saveAssets();
  EXPECT_FALSE(session.as.isAssetModified(assetFile));
}

namespace {
// A resource that counts how often it is saved: every read of `value` is one.
class SweepCountedResource : public PhResource {
public:
  static inline std::atomic<int> reads{0};
  double value() const {
    ++reads;
    return _value;
  }
  void setValue(double value) {
    _value = value;
    notifyPropertyChanged("value");
  }
  // As a remote tool or a script that sets a member directly: nothing said.
  void setQuietly(double value) { _value = value; }

private:
  double _value = 0.0;
};
} // namespace

PH_REGISTRATION {
  PhType<SweepCountedResource>("SweepCountedResource")
      .base<PhResource>()
      .constructor<>()
      .property("value", &SweepCountedResource::value,
                &SweepCountedResource::setValue);
}

// update() looks at every asset every second, and saving a model's baked
// clips is a hundred megabytes: an asset whose resources say nothing changed
// is not saved again. What a save writes, and asking directly, still compare.
TEST(PhAssetSaveStateTest, AnAssetNothingTouchedIsNotSavedAgainEverySecond) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();
  const std::string path = (p.assets / "Counted.asset").string();
  ASSERT_TRUE(as.createAsset("SweepCountedResource", path));
  auto res =
      std::dynamic_pointer_cast<SweepCountedResource>(as.openAsset(path));
  ASSERT_NE(res, nullptr);

  std::vector<bool> told;
  const auto listener =
      as.modifiedChanged().connect([&](const PhAssetModifiedEvent &event) {
        told.push_back(event.modified);
      });
  const auto sweep = [&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    as.update();
  };
  as.update(); // the first look, owed since someone listens
  const int afterFirst = SweepCountedResource::reads;
  sweep();
  sweep();
  EXPECT_EQ(SweepCountedResource::reads, afterFirst)
      << "saved again with nothing changed";

  res->setValue(2.0);
  sweep();
  EXPECT_GT(SweepCountedResource::reads, afterFirst);
  EXPECT_EQ(told, std::vector<bool>{true});

  // An edit nothing announced is still found by whoever asks, and by a save.
  ASSERT_TRUE(as.saveInstanceAsset(path));
  as.update();
  res->setQuietly(3.0);
  EXPECT_TRUE(as.isAssetModified(path));
  as.modifiedChanged().disconnect(listener);
  rs.finalize();
}

// Whoever shows it is told from update(), without asking -- an edit made
// without a command (a remote tool, a script) included.
TEST(PhAssetSaveStateTest, WhoeverListensIsToldWhenAnAssetComesToNeedSaving) {
  TempProject p;
  PhFilePath::setAssetsRoot(p.assets.string());
  PhResourceServer rs;
  rs.initialize();
  PhAssetServer as;
  as.setResourceServer(&rs);
  as.initialize();
  const std::string box = (p.assets / "Box.asset").string();
  ASSERT_TRUE(as.createAsset("BoxMesh3dResource", box));
  auto res = std::dynamic_pointer_cast<PhBoxMesh3dResource>(as.openAsset(box));
  ASSERT_NE(res, nullptr);

  std::vector<std::pair<std::string, bool>> told;
  const auto listener =
      as.modifiedChanged().connect([&](const PhAssetModifiedEvent &event) {
        told.emplace_back(event.assetPath, event.modified);
      });
  const auto waitFor = [&](size_t count) {
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (told.size() < count && std::chrono::steady_clock::now() < until) {
      as.update();
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return told.size() >= count;
  };
  as.update();
  EXPECT_TRUE(told.empty()) << "nothing to tell yet";

  res->setSize({2.0f, 3.0f, 4.0f});
  ASSERT_TRUE(waitFor(1));
  ASSERT_TRUE(as.saveInstanceAsset(box));
  ASSERT_TRUE(waitFor(2));
  as.modifiedChanged().disconnect(listener);
  const std::string canonical = fs::canonical(box).string();
  EXPECT_EQ(told, (std::vector<std::pair<std::string, bool>>{
                      {canonical, true}, {canonical, false}}));
  rs.finalize();
}

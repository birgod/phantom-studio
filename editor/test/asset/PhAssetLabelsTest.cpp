#include "PhEditor.hpp"
#include "asset/PhAssetBrowserModel.hpp"
#include "asset/PhAssetOrigins.hpp"
#include "asset/PhAssetTreeModel.hpp"
#include "common/PhEditorSessionBackend.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhFileImporter3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <atomic>
#include <chrono>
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
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

// What the "New Asset" menu calls things.
//
// The labels are derived from type names by stripping the parts that read as
// noise ("Resource", "Component3d"), and one of those rules ate the "2d" / "3d"
// off Scene2d and Scene3d -- the two entries that differed in nothing else. The
// menu offered "Scene" twice, and which one a person got was a coin toss.
namespace {

class PhAssetLabelsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  PhAssetBrowserModel model;
};

TEST_F(PhAssetLabelsTest, ASceneIsLabelledWithItsKind) {
  EXPECT_EQ(model.displayTypeName("Scene3d"), "3D Scene");
  EXPECT_EQ(model.displayTypeName("SceneComposite"), "Composite Scene");
  // GraphScene says "Graph" in its own name, and is not called "Graph Graph".
  EXPECT_EQ(model.displayTypeName("GraphScene"), "Graph Scene");
}

// The menu entry and the file it writes say the same thing, because they are
// the same string. They used to be two, and disagreed.
TEST_F(PhAssetLabelsTest, ANewSceneIsNamedAfterItsEntry) {
  EXPECT_EQ(model.defaultAssetName("Scene3d"), "New 3D Scene");
  EXPECT_EQ(model.defaultAssetName("SceneComposite"), "New Composite Scene");
}

TEST_F(PhAssetLabelsTest, ALicenceIsShortOnAPicture) {
  const auto label = [](const char *license) {
    return PhAssetOrigins::licenseLabel(
        {.provider = "BlendKit", .license = license});
  };
  EXPECT_EQ(label("CC0-1.0"), "CC0");
  EXPECT_EQ(label("CC-BY-4.0"), "CC BY");
  EXPECT_EQ(label("CC-BY-NC-SA-4.0"), "CC BY-NC-SA");
  EXPECT_EQ(label("BlendKit Royalty Free"), "Royalty Free");
  EXPECT_EQ(label("MIT"), "MIT");
  EXPECT_EQ(label(""), "");
}

// The address is what a site said, or a project somebody else made.
TEST_F(PhAssetLabelsTest, OnlyAWebPageIsLinkedTo) {
  for (const char *url : {"file:///C:/Windows/notepad.exe", "example.com", ""})
    EXPECT_EQ(PhAssetOrigins::describe({.provider = "Site", .url = url})["url"],
              "")
        << url;
  EXPECT_TRUE(PhAssetOrigins::describe({}).isEmpty());
}

TEST_F(PhAssetLabelsTest, AssetTreeExpansionUsesStablePaths) {
  PhAssetTreeModel tree(&model);
  tree.setExpandedPaths(
      {"/project/assets", "/project/assets/models", "/project/assets"});

  EXPECT_EQ(tree.expandedPaths(),
            QStringList({"/project/assets", "/project/assets/models"}));
  EXPECT_TRUE(tree.isPathExpanded("/project/assets"));

  tree.setPathExpanded("/project/assets/models", false);
  tree.setPathExpanded("/project/assets/textures", true);
  EXPECT_EQ(tree.expandedPaths(),
            QStringList({"/project/assets", "/project/assets/textures"}));
}

TEST_F(PhAssetLabelsTest, AssetTreeExpansionSurvivesSessionRoundTrip) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const std::string path = dir.filePath("session.toml").toStdString();

  PhEditorSession saved;
  saved.assets.treeStateSaved = true;
  saved.assets.expanded = {"/project/assets", "/project/assets/models"};
  ASSERT_TRUE(PhEditorSessionBackend::save(saved, path));

  PhEditorSession loaded;
  ASSERT_TRUE(PhEditorSessionBackend::load(loaded, path));
  EXPECT_TRUE(loaded.assets.treeStateSaved);
  EXPECT_EQ(loaded.assets.expanded, saved.assets.expanded);
}

TEST_F(PhAssetLabelsTest, WrongSameStemAssetDoesNotHideImportableSource) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const std::filesystem::path root = dir.path().toStdString();
  const auto xml = root / "mug.xml";
  const auto png = root / "mug.png";
  std::ofstream(xml) << "<mujoco/>";
  std::ofstream(png) << "png";

  PhAsset wrong;
  wrong.id = PhAsset::generateId();
  wrong.typeName = "ImageTextureResource";
  wrong.mode = PhAssetMode::Reference;
  wrong.source = png.string();
  wrong.originalName = "mug";
  const auto assetPath = root / "mug.asset";
  ASSERT_TRUE(wrong.save(assetPath.string()));

  auto &engine = PhEngine::instance();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *drops = engine.findSubsystem<PhDropServer>();
  ASSERT_NE(assets, nullptr);
  ASSERT_NE(resources, nullptr);
  ASSERT_NE(drops, nullptr);
  ASSERT_TRUE(assets->loadAsset(assetPath.string()));

  // A file is importable when something imports its kind, and what imports
  // .xml is a plugin that is not in every build. So the test brings an
  // importer of its own, unless the plugin is here with the real one.
  class XmlImporter : public PhFileImporter3dInterface {
  public:
    const char *name() const override { return "test-xml"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> extensions{"xml"};
      return extensions;
    }
    std::unique_ptr<PhNode3d> import(const PhDropPayload &,
                                     PhDropServer &) override {
      return nullptr;
    }
  };
  const bool ownImporter = !drops->hasFileImporter3d("xml");
  if (ownImporter)
    PhFileImporters3d().add(std::make_shared<XmlImporter>());

  model.setAssetServer(assets);
  model.setResourceServer(resources);
  model.setRootPath(dir.path());
  EXPECT_TRUE(model.hasPath(dir.filePath("mug.xml")));

  if (ownImporter)
    PhFileImporters3d().remove("test-xml");
  assets->unloadAsset(assetPath.string());
}

// A CAD file takes a minute to read. The browser reads every model it lists, on
// the main thread, so such a file is converted in the background first: when
// it is imported, and when a project is opened that has it but not yet what
// was made of it.
TEST_F(PhAssetLabelsTest, AModelSlowToReadIsConvertedInTheBackground) {
  class SlowCodec : public Ph3dCodecInterface {
  public:
    const char *name() const override { return "test-slow"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> extensions{"obj"};
      return extensions;
    }
    bool decode(const std::string &, Ph3dDecodeResult &out,
                const Ph3dDecodeParams &) const override {
      const bool isHere = std::this_thread::get_id() == window;
      if (!isConverted && isHere)
        ++blocked;
      if (!isConverted && !isHere)
        ++conversions;
      isConverted = true;
      Ph3dDecodeNode node;
      node.name = "Part";
      out.nodes.push_back(node);
      return true;
    }
    bool needsConversion(const std::string &) const override {
      return !isConverted;
    }
    const std::thread::id window = std::this_thread::get_id();
    mutable std::atomic<bool> isConverted = false;
    mutable std::atomic<int> blocked = 0;
    mutable std::atomic<int> conversions = 0;
  };

  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const QString root = dir.filePath("project");
  std::filesystem::create_directories(root.toStdString());
  const QString source = dir.filePath("Arm.obj");
  std::ofstream(source.toStdString()) << "x";

  auto &engine = PhEngine::instance();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  ASSERT_NE(assets, nullptr);
  ASSERT_NE(resources, nullptr);
  const auto codec = std::make_shared<SlowCodec>();
  Ph3dCodecs().add(codec);
  model.setAssetServer(assets);
  model.setResourceServer(resources);
  model.setRootPath(root);

  EXPECT_TRUE(model.importAsReference(source));
  EXPECT_FALSE(model.hasPath(root + "/Arm.asset")) << "not waited for";
  EXPECT_TRUE(QTest::qWaitFor([&] {
    engine.update();
    return model.hasPath(root + "/Arm.asset");
  }));
  EXPECT_EQ(codec->conversions, 1);
  EXPECT_EQ(codec->blocked, 0);

  // As when the project is opened somewhere what was made of it is not.
  const PhAsset *asset =
      assets->findByPath((root + "/Arm.asset").toStdString());
  ASSERT_NE(asset, nullptr);
  resources->destroy(asset->id);
  assets->unloadAsset((root + "/Arm.asset").toStdString());
  codec->isConverted = false;
  codec->conversions = 0;
  PhAssetBrowserModel other;
  other.setAssetServer(assets);
  other.setResourceServer(resources);
  other.setRootPath(root);
  EXPECT_TRUE(other.hasPath(root + "/Arm.asset"));
  other.refresh();
  EXPECT_TRUE(QTest::qWaitFor([&] {
    engine.update();
    return codec->isConverted.load();
  }));
  EXPECT_TRUE(resources->waitForLoads(std::chrono::seconds(5)));
  engine.update();
  EXPECT_EQ(codec->conversions, 1);
  EXPECT_EQ(codec->blocked, 0);

  assets->unloadAsset((root + "/Arm.asset").toStdString());
  Ph3dCodecs().remove("test-slow");
}

// The model was exported again under its name: reimported, it is listed with
// the parts it has now, and what was changed on them here is still changed.
TEST_F(PhAssetLabelsTest, AReimportedModelIsWhatItsFileHolds) {
  class ExportCodec : public Ph3dCodecInterface {
  public:
    const char *name() const override { return "test-export"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> extensions{"obj"};
      return extensions;
    }
    bool decode(const std::string &, Ph3dDecodeResult &out,
                const Ph3dDecodeParams &) const override {
      out = file;
      return true;
    }
    Ph3dDecodeResult file;
  };
  const auto primitive = [](const char *key) {
    Ph3dDecodePrimitive made;
    made.key = key;
    made.material = 0;
    made.mesh.vertices.resize(3);
    return made;
  };

  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const QString root = dir.filePath("project");
  std::filesystem::create_directories(root.toStdString());
  const QString source = dir.filePath("Arm.obj");
  std::ofstream(source.toStdString()) << "x";
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  auto &resources = PhEngine::instance().getSubsystem<PhResourceServer>();
  const auto codec = std::make_shared<ExportCodec>();
  codec->file.materials.resize(1);
  codec->file.materials[0].key = "Paint";
  codec->file.primitives = {primitive("Body")};
  Ph3dCodecs().add(codec);
  model.setAssetServer(&assets);
  model.setResourceServer(&resources);
  model.setRootPath(root);
  ASSERT_TRUE(model.importAsReference(source));

  const QString asset = root + "/Arm.asset";
  const auto container = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      assets.openAsset(asset.toStdString()));
  ASSERT_NE(container, nullptr);
  const auto paint = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      container->findMaterial("materials/Paint"));
  ASSERT_NE(paint, nullptr);
  paint->setBaseMetalness(0.25f);

  codec->file.primitives = {primitive("Body"), primitive("Hand")};
  codec->file.materials[0].baseMetalness = 0.75f;
  codec->file.materials[0].specularRoughness = 0.125f;
  EXPECT_FALSE(model.hasPath(asset + "#mesh:meshes/Hand"));
  model.reimportInteractive(asset);
  EXPECT_TRUE(model.hasPath(asset + "#mesh:meshes/Hand"));
  EXPECT_EQ(assets.openAsset(asset.toStdString()), container);
  EXPECT_EQ(container->findMaterial("materials/Paint"), paint);
  EXPECT_FLOAT_EQ(paint->specularRoughness(), 0.125f) << "as in the file";
  EXPECT_FLOAT_EQ(paint->baseMetalness(), 0.25f) << "as it was set here";
  EXPECT_TRUE(assets.isAssetModified(asset.toStdString()));

  // What is taken out of a model is from where the model is.
  EXPECT_TRUE(
      assets.setOrigin(asset.toStdString(), {.provider = "Site",
                                             .url = "https://example.com/arm",
                                             .license = "CC-BY-4.0"}));
  for (const char *part : {"", "#mesh:meshes/Hand"}) {
    model.previewSelectPath(asset + part);
    EXPECT_EQ(model.selectedOrigin()["url"], "https://example.com/arm") << part;
  }
  model.previewSelectPath({});
  EXPECT_TRUE(model.selectedOrigin().isEmpty());

  Ph3dCodecs().remove("test-export");
  assets.unloadProjectAssets();
}

// A search that nothing matched took the project's own folder out of the tree
// while the browser was still in it, and the next refresh read the freed node.
TEST_F(PhAssetLabelsTest, ASearchThatFindsNothingKeepsTheProjectFolder) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const QString root = dir.filePath("project");
  std::filesystem::create_directories(root.toStdString());
  std::ofstream((root + "/Look.prefab").toStdString()) << "x";
  model.setRootPath(root);
  ASSERT_TRUE(model.hasPath(root + "/Look.prefab"));

  model.setSearchText("nothing is called this");
  EXPECT_TRUE(model.hasPath(root));
  EXPECT_FALSE(model.hasPath(root + "/Look.prefab"));
  ASSERT_FALSE(model.rootNode()->children.empty());
  EXPECT_EQ(model.currentPath(), root);

  // Typing on, and a file that changes meanwhile, refresh it again.
  model.refresh();
  model.setSearchText("look");
  EXPECT_TRUE(model.hasPath(root + "/Look.prefab"));
  EXPECT_EQ(model.currentPath(), root);
}

// Creating an asset rebuilds the tree, and the list's reset runs QML that reads
// the tree view (a rename field losing focus). The tree model was reset only
// after that, so the view walked indexes into the nodes just freed and the
// editor crashed creating a scene with the browser showing the tree. The tree
// is whole before the list's reset ends, and in a reset from before the old
// nodes go.
TEST_F(PhAssetLabelsTest, TheTreeIsWholeWhenTheListResets) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  std::filesystem::create_directories(dir.filePath("models").toStdString());
  std::ofstream(dir.filePath("models/notes.txt").toStdString()) << "x";

  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);
  model.setAssetServer(assets);
  model.setRootPath(dir.path());
  PhAssetTreeModel tree(&model);

  std::vector<std::string> order;
  QObject::connect(&tree, &QAbstractItemModel::modelAboutToBeReset,
                   [&] { order.push_back("tree begins"); });
  QObject::connect(&tree, &QAbstractItemModel::modelReset,
                   [&] { order.push_back("tree ends"); });
  QObject::connect(&model, &QAbstractItemModel::modelAboutToBeReset,
                   [&] { order.push_back("list begins"); });
  QObject::connect(&model, &QAbstractItemModel::modelReset, [&] {
    order.push_back("list ends");
    const QModelIndex project = tree.index(0, 0);
    const QModelIndex models = tree.index(0, 0, project);
    EXPECT_EQ(tree.parent(models), project);
    EXPECT_EQ(tree.data(models, PhAssetBrowserModel::NameRole).toString(),
              "models");
  });

  const std::vector<std::string> expected{"tree begins", "list begins",
                                          "tree ends", "list ends"};
  model.refresh();
  EXPECT_EQ(order, expected);

  order.clear();
  model.setSortAscending(!model.sortAscending());
  EXPECT_EQ(order, expected);
}

// A picture is of the file, and nothing else asks again after a save: the
// browser went on showing the asset as it was until it was listed anew.
TEST_F(PhAssetLabelsTest, ASavedAssetIsPicturedAnew) {
  namespace fs = std::filesystem;
  // The picture is made on a worker and arrives through the event loop.
  int argc = 1;
  char name[] = "PhAssetLabelsTest";
  char *argv[] = {name, nullptr};
  const QCoreApplication app(argc, argv);
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  const fs::path root = dir.path().toStdString();
  PhFilePath::setCacheRoot(root / "cache");
  fs::create_directories(root / "assets");
  const fs::path picture = root / "assets" / "swatch.png";
  ASSERT_TRUE(PhWriteImage(
      picture.string(),
      *PhImage::createSolid(16, 16, PhColor(1.0f, 0.0f, 0.0f, 1.0f))));

  PhAsset swatch;
  swatch.id = PhAsset::generateId();
  swatch.typeName = "ImageTextureResource";
  swatch.mode = PhAssetMode::Reference;
  swatch.source = picture.string();
  const fs::path assetPath = root / "assets" / "swatch.asset";
  ASSERT_TRUE(swatch.save(assetPath.string()));
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(assets.loadAsset(assetPath.string()));

  // By name: a pointer to the signal needs the class's meta object, which the
  // editor's library does not export on Windows.
  const QSignalSpy pictured(&model, SIGNAL(thumbnailReady(QString)));
  model.setAssetServer(&assets);
  model.setPreviewServer(&PhEngine::instance().getSubsystem<PhPreviewServer>());
  model.setRootPath(dir.filePath("assets"));
  ASSERT_TRUE(QTest::qWaitFor([&] { return pictured.count() == 1; }));

  // As the engine tells it, which is not how Qt writes it on Windows.
  const QString known = QString::fromStdString(assets.pathForId(swatch.id));
  const QString listed = dir.filePath("assets/swatch.asset");
  // Changed and changed back: the picture there is still the file's.
  model.setAssetModified(known, true);
  model.setAssetModified(known, false);
  QTest::qWait(50);
  EXPECT_EQ(pictured.count(), 1);

  model.setAssetModified(known, true);
  EXPECT_TRUE(model.isPathModified(listed));
  fs::last_write_time(picture, fs::file_time_type::clock::now() +
                                   std::chrono::seconds(5));
  model.setAssetModified(known, false);
  EXPECT_FALSE(model.isPathModified(listed));
  EXPECT_TRUE(QTest::qWaitFor([&] { return pictured.count() == 2; }));
  assets.unloadAsset(assetPath.string());
}

// Files brought in together, where one of their names is there already: Replace
// takes the one that was there, and never one that has just come in.
TEST_F(PhAssetLabelsTest, AnImportNeverReplacesWhatItBroughtIn) {
  namespace fs = std::filesystem;
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);
  const auto line = [](const fs::path &path) {
    std::string text;
    std::ifstream in(path);
    std::getline(in, text);
    return text;
  };
  for (const PhImportClash clash :
       {PhImportClash::KeepBoth, PhImportClash::Replace}) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root = dir.path().toStdString();
    for (const char *folder : {"assets", "a", "b"}) {
      fs::create_directories(root / folder);
      std::ofstream(root / folder / "notes.txt") << folder;
    }
    model.setAssetServer(assets);
    model.setRootPath(dir.filePath("assets"));
    ASSERT_TRUE(
        model.importSources({{dir.filePath("a/notes.txt"), PhAssetMode::Copy},
                             {dir.filePath("b/notes.txt"), PhAssetMode::Copy}},
                            clash));

    const fs::path in = root / "assets";
    if (clash == PhImportClash::Replace) {
      EXPECT_EQ(line(in / "notes.txt"), "a");
      EXPECT_EQ(line(in / "notes 1.txt"), "b");
      EXPECT_FALSE(fs::exists(in / "notes 2.txt"));
    } else {
      EXPECT_EQ(line(in / "notes.txt"), "assets");
      EXPECT_EQ(line(in / "notes 1.txt"), "a");
      EXPECT_EQ(line(in / "notes 2.txt"), "b");
      EXPECT_TRUE(model.hasPath(dir.filePath("assets/notes 2.asset")));
    }
    assets->unloadProjectAssets();
  }
}

// The rule the scene labels broke, over every type the menu offers: a label
// that another type in the same submenu already uses picks nothing.
TEST_F(PhAssetLabelsTest, NoTwoEntriesInASubmenuReadTheSame) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const std::vector<std::string> types = assets->availableAssetTypes();
  ASSERT_FALSE(types.empty());

  std::map<std::string, std::set<std::string>> byCategory;
  for (const std::string &type : types) {
    const std::string label =
        model.displayTypeName(QString::fromStdString(type)).toStdString();
    EXPECT_FALSE(label.empty()) << type;
    const std::string category = PhAssetTypes::describe(type).group;
    EXPECT_TRUE(byCategory[category].insert(label).second)
        << category << " offers \"" << label << "\" twice; " << type
        << " needs a name of its own";
  }
}

} // namespace

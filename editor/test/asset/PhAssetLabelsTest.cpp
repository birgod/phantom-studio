#include "PhEditor.hpp"
#include "asset/PhAssetBrowserModel.hpp"
#include "asset/PhAssetTreeModel.hpp"
#include "common/PhEditorSessionBackend.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhFileImporter3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhDropServer.hpp>

#include <QTemporaryDir>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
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
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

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

  auto &engine = PhEngine::getInstance();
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

// The rule the scene labels broke, over every type the menu offers: a label
// that another type in the same submenu already uses picks nothing.
TEST_F(PhAssetLabelsTest, NoTwoEntriesInASubmenuReadTheSame) {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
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

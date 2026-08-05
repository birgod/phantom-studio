#include "PhAssetBrowserModel.hpp"

#include <PhAssetServer.hpp>
#include <PhAssetTypeDesc.hpp>
#include <PhEngine.hpp>
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <vector>

// What the "New Asset" menu calls things.
//
// The labels are derived from type names by stripping the parts that read as
// noise ("Resource", "Component3d"), and one of those rules ate the "2d" / "3d"
// off Scene2d and Scene3d -- the two entries that differ in nothing else. The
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
  EXPECT_EQ(model.displayTypeName("Scene2d"), "2D Scene");
  // GraphScene says "Graph" in its own name, and is not called "Graph Graph".
  EXPECT_EQ(model.displayTypeName("GraphScene"), "Graph Scene");
}

// The menu entry and the file it writes say the same thing, because they are
// the same string. They used to be two, and disagreed.
TEST_F(PhAssetLabelsTest, ANewSceneIsNamedAfterItsEntry) {
  EXPECT_EQ(model.defaultAssetName("Scene3d"), "New 3D Scene");
  EXPECT_EQ(model.defaultAssetName("Scene2d"), "New 2D Scene");
}

// The rule the scene labels broke, over every type the menu offers: a label
// that another type in the same submenu already uses picks nothing.
TEST_F(PhAssetLabelsTest, NoTwoEntriesInASubmenuReadTheSame) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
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

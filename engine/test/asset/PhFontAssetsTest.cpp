#include "asset/PhFontAssets.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/node/PhConvertToShapesCommand.hpp"
#include "font/PhFontSystem.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "resource/font/PhSystemFontResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "PhProject.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// Fonts that become assets of the project.
namespace {
namespace fs = std::filesystem;

class PhFontAssetsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    _dir = fs::temp_directory_path() /
           ("ph-fonts-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    ASSERT_TRUE(PhProject::create(_dir.string(), "Fonts"));
    ASSERT_TRUE(PhEngine::instance().openProject(_dir.string()));
  }
  void TearDown() override {
    PhEngine::instance().closeProject();
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }
  static PhAssetServer &assets() {
    return *PhEngine::instance().findSubsystem<PhAssetServer>();
  }
  static std::shared_ptr<PhSystemFontResource> font(const std::string &family,
                                                    const std::string &style) {
    auto made = std::make_shared<PhSystemFontResource>();
    made->setFamily(family);
    made->setStyle(style);
    return made;
  }
  static size_t countOf(const char *type) {
    return assets().assetPathsOfType(type).size();
  }

  fs::path _dir;
};

} // namespace

TEST_F(PhFontAssetsTest, AnInstalledFontIsMadeOnce) {
  const auto first = phFontAssetOf(assets(), font("Some/Family", "Bold"));
  ASSERT_TRUE(first);
  const std::string path = assets().pathForId(first->id());
  EXPECT_TRUE(fs::exists(_dir / "assets" / "Fonts" / "Some_Family Bold.asset"))
      << path;
  EXPECT_EQ(phFontAssetOf(assets(), first), first) << "it is one already";
  EXPECT_EQ(phFontAssetOf(assets(), font("Some/Family", "Bold")), first);
  EXPECT_NE(phFontAssetOf(assets(), font("Some/Family", "")), first);
  EXPECT_EQ(countOf("SystemFontResource"), 2u);
  EXPECT_FALSE(phFontAssetOf(assets(), nullptr));

  // It is there when the project is opened again.
  const std::string id = first->id();
  ASSERT_TRUE(PhEngine::instance().openProject(_dir.string()));
  const auto again = std::dynamic_pointer_cast<PhSystemFontResource>(
      assets().openAssetById(id));
  ASSERT_TRUE(again);
  EXPECT_EQ(again->family(), "Some/Family");
  EXPECT_EQ(again->style(), "Bold");
}

TEST_F(PhFontAssetsTest, AFontFileIsCopiedOnce) {
  const auto found = PhFontSystem::find("", "Arial", "Regular");
  if (!found || found->index != 0 || !found->file.ends_with(".ttf"))
    GTEST_SKIP() << "no font in a .ttf on this computer";
  const fs::path outside = _dir / "outside" / "Mine.ttf";
  fs::create_directories(outside.parent_path());
  fs::copy_file(found->file, outside);
  const auto from = [&] {
    auto made = std::make_shared<PhFileFontResource>();
    made->setSourcePath(outside.string());
    return made;
  };
  const auto first = phFontAssetOf(assets(), from());
  ASSERT_TRUE(first);
  first->load();
  EXPECT_TRUE(first->isFaceReady());
  EXPECT_TRUE(fs::exists(_dir / "assets" / "Fonts" / "Mine.ttf"));
  EXPECT_EQ(phFontAssetOf(assets(), from()), first);
  // Another one of the same name takes nothing from it.
  std::ofstream(outside, std::ios::binary | std::ios::app) << "more";
  const auto second = phFontAssetOf(assets(), from());
  ASSERT_TRUE(second);
  EXPECT_NE(second, first);
  EXPECT_EQ(countOf("FileFontResource"), 2u);
  fs::remove(outside);
  EXPECT_FALSE(phFontAssetOf(assets(), from())) << "there is none";
}

TEST_F(PhFontAssetsTest, TextsOfALottieAreInFontsOfTheProject) {
  if (!PhFontSystem::find("", "Arial", "Regular"))
    GTEST_SKIP() << "no fonts on this computer";
  const fs::path file = _dir / "text.json";
  const auto text = [](const char *words) {
    return std::string(
               R"({"ty":5,"ip":0,"op":10,"ks":{"p":{"k":[10,50]}},"t":{"d":{"k":[)"
               R"({"t":0,"s":{"f":"F","s":20,"t":")") +
           words + R"("}}]}}})";
  };
  std::ofstream(file) << R"({"fr":10,"ip":0,"op":10,"w":100,"h":100,"fonts":)"
                         R"({"list":[{"fName":"F","fFamily":"Arial",)"
                         R"("fStyle":"Regular"}]},"layers":[)"
                      << text("One") << "," << text("Two") << "]}";
  auto animation = std::make_shared<PhLottieResource>();
  animation->loadSource(file.string());
  animation->load();
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Lottie");
  layer->setSize({100.0f, 100.0f});
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  lottie->setAnimation(PhRef<PhLottieResource>(animation));
  layer->addComponent(lottie);

  PhConvertToShapesCommand convert(layer);
  ASSERT_EQ(convert.whyNot(), "");
  convert.execute();
  ASSERT_EQ(layer->childCount(), 2u);
  EXPECT_EQ(countOf("SystemFontResource"), 1u);
  for (const PhLayer *each : layer->children()) {
    const auto *shown = each->getComponent<PhTextLayerComponent>();
    ASSERT_TRUE(shown);
    ASSERT_TRUE(shown->font());
    EXPECT_FALSE(assets().pathForId(shown->font()->id()).empty());
    EXPECT_GT(shown->contentSize().x(), 0.0f);
  }
  convert.undo();
  EXPECT_EQ(layer->childCount(), 0u);
  EXPECT_EQ(countOf("SystemFontResource"), 1u);
}

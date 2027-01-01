// What a part of the library looks like, drawn from its prefab.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "os/PhFilePath.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhTextComponent3d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhPrefabLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhSolidColorLayerComponent.hpp"
#include "scene/composite/components/PhSpriteLayerComponent.hpp"
#include "scene/prefab/PhPartLibrary.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

class PhPartPicture : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    root = fs::temp_directory_path() /
           (std::string("PhPartPictureTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Pictures"));
    ASSERT_NE(PhEngine::instance().openProject(PhFilePath::toUtf8(root)),
              nullptr);
  }
  void TearDown() override {
    if (!_engineReady)
      return;
    PhEngine::instance().closeProject();
    fs::remove_all(root);
  }

  std::shared_ptr<PhImage> drawn(const PhSceneNode &node) {
    const std::string path = PhFilePath::toUtf8(root / "assets/It.prefab");
    EXPECT_TRUE(PhSceneNodeArchive::savePrefab(node, path));
    return phDrawPrefab("assets://It.prefab", 128);
  }

  fs::path root;
};

bool PhPartPicture::_engineReady = false;

template <typename T> std::shared_ptr<T> give(PhLayer &layer) {
  auto component = std::make_shared<T>();
  layer.addComponent(component);
  layer.addComponent(std::make_shared<PhRendererLayerComponent>());
  return component;
}

} // namespace

TEST_F(PhPartPicture, ShowsAllOfItInTheMiddleWhereverItStands) {
  // Wider than what holds it, and all of it off to one side.
  PhLayer top("Top");
  top.setSize({10.0f, 10.0f});
  for (const auto &[x, color] :
       {std::pair{500.0f, PhColor(1.0f, 0.0f, 0.0f)},
        std::pair{700.0f, PhColor(0.0f, 0.0f, 1.0f)}}) {
    PhLayer *half = top.createChild("Half");
    half->setPosition({x, 300.0f});
    half->setSize({200.0f, 200.0f});
    give<PhSolidColorLayerComponent>(*half)->setColor(color);
  }
  const auto picture = drawn(top);
  ASSERT_NE(picture, nullptr);
  ASSERT_EQ(picture->width(), 128);
  const PhColor left = picture->getPixel(32, 64);
  const PhColor right = picture->getPixel(96, 64);
  EXPECT_GT(left.r, 0.9f);
  EXPECT_LT(left.b, 0.1f);
  EXPECT_GT(right.b, 0.9f);
  EXPECT_LT(right.r, 0.1f);
  // As wide as it is high twice over: nothing above and below.
  EXPECT_LT(picture->getPixel(64, 10).a, 0.1f);
  EXPECT_LT(picture->getPixel(64, 118).a, 0.1f);
}

TEST_F(PhPartPicture, WaitsForThePicturesItUses) {
  PhImage image(64, 64, PhPixelFormat::RGB8);
  for (int i = 0; i < 64 * 64; ++i) {
    image.data()[i * 3] = 0;
    image.data()[i * 3 + 1] = 255;
    image.data()[i * 3 + 2] = 0;
  }
  ASSERT_TRUE(
      PhWriteImage(PhFilePath::toUtf8(root / "assets/Green.png"), image));
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = "ImageTextureResource";
  asset.source = "assets://Green.png";
  const std::string path = PhFilePath::toUtf8(root / "assets/Green.asset");
  ASSERT_TRUE(asset.save(path));
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(assets.loadAsset(path));
  PhLayer top("Top");
  top.setSize({200.0f, 200.0f});
  give<PhSpriteLayerComponent>(top)->setTexture(PhRef<PhTextureResource>(
      std::dynamic_pointer_cast<PhTextureResource>(assets.openAsset(path))));
  const auto picture = drawn(top);
  ASSERT_NE(picture, nullptr);
  const PhColor middle = picture->getPixel(64, 64);
  EXPECT_GT(middle.g, 0.9f);
  EXPECT_LT(middle.r, 0.1f);
}

TEST_F(PhPartPicture, OfNodesInSpaceIsDrawnToo) {
  PhNode3d node("Words");
  node.createNodeComponent("TextComponent3d");
  auto *text = node.getComponent<PhTextComponent3d>();
  ASSERT_NE(text, nullptr);
  text->setText("HHHH");
  node.getComponent<PhMeshRendererComponent3d>()->onMadeNew();
  const auto picture = drawn(node);
  ASSERT_NE(picture, nullptr);
  if (const char *to = std::getenv("PH_PICTURE_IMAGE"))
    PhWriteImage(to, *picture);
  int covered = 0;
  for (int y = 0; y < picture->height(); ++y)
    for (int x = 0; x < picture->width(); ++x)
      covered += picture->getPixel(x, y).a > 0.9f;
  EXPECT_GT(covered, 300);
}

// What a timeline brings on and takes off is not there at all before and after.
TEST_F(PhPartPicture, ATitleIsAllThereOrNotAtAll) {
  auto &library = PhEngine::instance().getSubsystem<PhPartLibrary>();
  int count = 0;
  for (const PhPart &part : library.parts()) {
    SCOPED_TRACE(part.name);
    std::string error;
    const std::string path = library.bring(part.prefab, error);
    PhLayer layer("Use");
    ASSERT_TRUE(PhPrefabUse::place(layer, path)) << error;
    auto *use = layer.getComponent<PhPrefabLayerComponent>();
    const auto controls = use->prefabUse().controlNames();
    if (std::ranges::find(controls, "shown") == controls.end())
      continue;
    ++count;
    using Members = std::map<std::string, PhVariant>;
    for (const double shown : {0.0, 1.0}) {
      use->setValues(PhVariant(
          std::make_shared<Members>(Members{{"shown", PhVariant(shown)}})));
      EXPECT_EQ(drawn(layer) != nullptr, shown > 0.0) << "at " << shown;
    }
  }
  EXPECT_GE(count, 12);
}

TEST_F(PhPartPicture, OfNothingToSeeThereIsNone) {
  EXPECT_EQ(drawn(PhLayer("Empty")), nullptr);
  EXPECT_EQ(phDrawPrefab("assets://None.prefab", 128), nullptr);
}

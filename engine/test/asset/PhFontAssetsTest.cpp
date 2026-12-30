#include "asset/PhFontAssets.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/preview/PhFontPreviewProvider.hpp"
#include "command/PhCommandServer.hpp"
#include "command/node/PhConvertToShapesCommand.hpp"
#include "command/property/PhFontSetEdits.hpp"
#include "core/PhImage.hpp"
#include "font/PhFontFallback.hpp"
#include "font/PhFontSystem.hpp"
#include "render/PhPanelPainter.hpp"
#include "render/PhShape2d.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "resource/font/PhFontSetResource.hpp"
#include "resource/font/PhSystemFontResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhButtonLayerComponents.hpp"
#include "scene/composite/components/PhDrawingLayerComponent.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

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

namespace {

PhRef<PhFontResource> refTo(std::shared_ptr<PhFontResource> font) {
  return PhRef<PhFontResource>(std::move(font));
}

// A Latin font, and one for the Japanese it has not.
class PhFontSetTest : public PhFontAssetsTest {
protected:
  void SetUp() override {
    PhFontAssetsTest::SetUp();
    if (HasFatalFailure())
      return;
    const auto familyOf = [](std::initializer_list<const char *> names,
                             char32_t letter) -> std::string {
      for (const char *name : names)
        if (const auto found = PhFontSystem::faceFor(name, "");
            found && found->family == name) {
          PhFontFace face;
          if (face.open(found->file, found->index) && face.hasGlyph(letter))
            return name;
        }
      return {};
    };
    _latin = familyOf({"Arial", "DejaVu Sans"}, U'A');
    _japanese = familyOf({"Meiryo", "MS Gothic", "Noto Serif CJK JP"}, U'あ');
    if (_latin.empty() || _japanese.empty())
      GTEST_SKIP() << "none of the fonts this goes by on this computer";
  }
  PhFontSet both() const {
    return {refTo(font(_latin, "")), refTo(font(_japanese, "")), 0.8f, 0.05f};
  }
  std::shared_ptr<PhFontSetResource> kept(const PhFontSet &set,
                                          const std::string &name = "Titles") {
    const std::string path = "assets://" + name + ".asset";
    EXPECT_TRUE(assets().createAsset("FontSetResource", path));
    return phKeepFontSet(assets(), path, set);
  }
  static PhTextLayerComponent *textOn(PhSceneComposite &scene) {
    auto text = std::make_shared<PhTextLayerComponent>();
    text->setFontSize(100);
    text->setText("Aあ");
    scene.rootLayer()->createChild("Text")->addComponent(text);
    return text.get();
  }
  static std::vector<float> drawnBy(PhTextLayerComponent &text) {
    text.onUpdateContent();
    return text.shape()->vertices;
  }
  static void dress(PhTextLayerComponent &text, const PhFontSet &set) {
    text.setFont(set.font);
    text.setFallbackFont(set.fallbackFont);
    text.setFallbackSize(set.fallbackSize);
    text.setFallbackOffset(set.fallbackOffset);
  }

  std::string _latin, _japanese;
};

} // namespace

TEST_F(PhFontSetTest, IsKeptWithFontsOfTheProject) {
  const auto set = kept(both());
  ASSERT_TRUE(set);
  EXPECT_EQ(countOf("SystemFontResource"), 2u);
  EXPECT_FALSE(assets().pathForId(set->font()->id()).empty());

  const std::string id = set->id();
  ASSERT_TRUE(PhEngine::instance().openProject(_dir.string()));
  const auto again =
      std::dynamic_pointer_cast<PhFontSetResource>(assets().openAssetById(id));
  ASSERT_TRUE(again);
  ASSERT_TRUE(again->font() && again->fallbackFont());
  EXPECT_EQ(dynamic_cast<PhSystemFontResource &>(*again->font()).family(),
            _latin);
  EXPECT_EQ(
      dynamic_cast<PhSystemFontResource &>(*again->fallbackFont()).family(),
      _japanese);
  EXPECT_FLOAT_EQ(again->fallbackSize(), 0.8f);
  EXPECT_FLOAT_EQ(again->fallbackOffset(), 0.05f);
}

TEST_F(PhFontSetTest, ATextInItIsAsOneThatHasAllOfItItself) {
  PhSceneComposite scene;
  PhTextLayerComponent &own = *textOn(scene), &with = *textOn(scene);
  dress(own, both());
  const auto set = kept(both());
  ASSERT_TRUE(set);
  with.setFont(refTo(set));
  EXPECT_EQ(drawnBy(with), drawnBy(own));

  // What is changed in the set is changed in the text.
  set->setFallbackSize(0.5f);
  own.setFallbackSize(0.5f);
  EXPECT_EQ(drawnBy(with), drawnBy(own));
  // It may go on from there.
  with.setFallbackSize(2.0f);
  own.setFallbackSize(1.0f);
  EXPECT_EQ(drawnBy(with), drawnBy(own));
  with.setFallbackSize(1.0f);
  set->setFallbackFont({});
  own.setFallbackFont({});
  own.setFallbackSize(0.5f);
  EXPECT_EQ(drawnBy(with), drawnBy(own));
  // As does a font of it.
  const auto before = drawnBy(with);
  dynamic_cast<PhSystemFontResource &>(*set->font()).setFamily(_japanese);
  EXPECT_NE(drawnBy(with), before);
}

// The controls of a panel and Drawings, which have no fields for it.
TEST_F(PhFontSetTest, WhatHasOnlyAFontIsInAllOfTheSet) {
  const auto set = kept({refTo(font(_latin, "")), refTo(font(_japanese, ""))});
  ASSERT_TRUE(set);
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Panel");
  layer->setSize({400.0f, 100.0f});
  auto button = std::make_shared<PhButtonLayerComponent>();
  auto drawing = std::make_shared<PhDrawingLayerComponent>();
  layer->addComponent(button);
  layer->addComponent(drawing);
  button->setFont(refTo(set));
  drawing->setFont(refTo(set));
  button->setTextSize(50.0f);

  // Its highest and its lowest corner, `stride` numbers to one.
  using Reach = std::pair<float, float>;
  const auto reachOf = [](const std::vector<float> &corners, size_t stride) {
    Reach reach{1e9f, -1e9f};
    for (size_t i = 1; i < corners.size(); i += stride)
      reach = {std::min(reach.first, corners[i]),
               std::max(reach.second, corners[i])};
    return reach;
  };
  const auto drawn = [&](const char *words) {
    button->setLabel(words);
    button->onUpdateContent();
    drawing->clear();
    drawing->text(words, {200.0f, 50.0f}, 50.0f, PhColor(1.0f, 1.0f, 1.0f),
                  PhTextAlign::Center);
    drawing->onUpdateContent();
    PhPanelPainter painter; // only the words
    painter.setFont(button->look().font());
    painter.text(words, {0.0f, 0.0f, 400.0f, 100.0f}, 50.0f,
                 PhColor(1.0f, 1.0f, 1.0f));
    const auto &batches = painter.batches();
    const Reach onPanel =
        batches.empty() ? Reach{} : reachOf(batches.front().shape.vertices, 2);
    // Up is up in a drawing.
    const Reach inDrawing = reachOf(drawing->shape()->vertices, 6);
    EXPECT_NEAR(onPanel.first, 100.0f - inDrawing.second * 100.0f, 0.1f);
    EXPECT_NEAR(onPanel.second, 100.0f - inDrawing.first * 100.0f, 0.1f);
    return onPanel;
  };
  const Reach latin = drawn("A"), full = drawn("あ");
  const float height = full.second - full.first;
  ASSERT_GT(height, 10.0f);

  // They follow the set.
  set->setFallbackSize(0.5f);
  const Reach small = drawn("あ");
  EXPECT_NEAR(small.second - small.first, height * 0.5f, 0.1f);
  set->setFallbackOffset(0.2f);
  EXPECT_NEAR(drawn("あ").first, small.first - 10.0f, 0.1f);
  EXPECT_EQ(drawn("A"), latin);
  set->setFallbackFont({});
  button->onUpdateContent();
  EXPECT_EQ(button->look().font().fallback, nullptr);
}

TEST_F(PhFontSetTest, WithNothingInItIsTheUsualFont) {
  PhFontSetResource set;
  set.load();
  EXPECT_EQ(set.choice(), phFontChoiceOf(nullptr, nullptr, 1.0f, 0.0f));
  EXPECT_EQ(set.isFaceReady(), phUsualFace() != nullptr);
  set.setFallbackSize(-3.0f);
  EXPECT_GT(set.fallbackSize(), 0.0f);
}

TEST_F(PhFontSetTest, OneInAnotherIsNeverInItself) {
  const auto inner = kept(both(), "Inner"), outer = kept({}, "Outer");
  ASSERT_TRUE(inner && outer);
  outer->setFont(refTo(inner));
  outer->setFallbackSize(0.5f);
  EXPECT_EQ(outer->choice().face, inner->font()->face());
  EXPECT_EQ(outer->choice().fallback, inner->fallbackFont()->face());
  EXPECT_FLOAT_EQ(outer->choice().fallbackSize, 0.4f);
  EXPECT_FLOAT_EQ(outer->choice().fallbackOffset, 0.05f);

  inner->setFont(refTo(outer));
  EXPECT_NE(inner->font().get(), outer.get());
  outer->setFallbackFont(refTo(outer));
  EXPECT_FALSE(outer->fallbackFont());

  // Kept anew there is no set in it.
  const auto flat = kept({refTo(outer), {}, 1.0f, 0.1f}, "Flat");
  ASSERT_TRUE(flat);
  EXPECT_EQ(flat->font().get(), inner->font().get());
  EXPECT_EQ(flat->fallbackFont().get(), inner->fallbackFont().get());
  EXPECT_FLOAT_EQ(flat->fallbackSize(), 0.4f);
  EXPECT_FLOAT_EQ(flat->fallbackOffset(), 0.15f);
}

TEST_F(PhFontSetTest, IsShownWithALetterOfEitherFont) {
  // Of what is drawn, in the left and the right half.
  const auto drawn = [this](const PhFontSet &fonts, const std::string &name) {
    const auto set = kept(fonts, name);
    PhAsset asset;
    asset.id = set->id();
    asset.typeName = "FontSetResource";
    const auto image = PhFontPreviewProvider().generate(asset, "", 128);
    std::pair<size_t, size_t> count{0, 0};
    if (image)
      for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x)
          if (image->data()[(y * 128 + x) * 4 + 3])
            ++(x < 64 ? count.first : count.second);
    return count;
  };
  PhFontSet fonts = both();
  const auto full = drawn(fonts, "Full");
  EXPECT_GT(full.first, 0u);
  EXPECT_GT(full.second, 0u);
  fonts.fallbackSize = 0.4f;
  EXPECT_LT(drawn(fonts, "Small").second, full.second / 2);
  // One without another font shows Latin letters.
  fonts.fallbackFont = {};
  EXPECT_GT(drawn(fonts, "Latin").second, 0u);
}

TEST_F(PhFontSetTest, IsUsedInOneStep) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhCommandServer>())
    engine.registerSubsystem(std::make_unique<PhCommandServer>());
  auto *commands = engine.findSubsystem<PhCommandServer>();
  commands->clear();
  PhSceneComposite scene;
  PhTextLayerComponent &text = *textOn(scene);
  dress(text, both());
  const auto fonts = phFontSetOf(text);
  ASSERT_TRUE(fonts);
  const auto before = drawnBy(text);
  const auto set = kept(*fonts);
  ASSERT_TRUE(set);
  phUseFontSet(commands, text, set);
  EXPECT_EQ(text.font().get(), set.get());
  EXPECT_FALSE(text.fallbackFont());
  EXPECT_FLOAT_EQ(text.fallbackSize(), 1.0f);
  EXPECT_FLOAT_EQ(text.fallbackOffset(), 0.0f);
  EXPECT_EQ(drawnBy(text), before) << "looks as it did";

  commands->undo();
  EXPECT_FALSE(commands->canUndo());
  EXPECT_EQ(text.font().get(), fonts->font.get());
  EXPECT_EQ(text.fallbackFont().get(), fonts->fallbackFont.get());
  EXPECT_FLOAT_EQ(text.fallbackSize(), 0.8f);
  EXPECT_EQ(drawnBy(text), before);
  commands->clear();
  EXPECT_FALSE(phFontSetOf(*scene.rootLayer()));
}

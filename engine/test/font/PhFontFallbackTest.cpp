#include "font/PhFontFallback.hpp"

#include "core/PhVectorDocument.hpp"
#include "font/PhFontSystem.hpp"
#include "font/PhRuby.hpp"
#include "font/PhTextLayout.hpp"
#include "render/PhShape2d.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/font/PhFileFontResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhTextComponent3d.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A text in a font that has not all of its letters.
namespace {

std::string firstOf(std::initializer_list<const char *> files) {
  for (const char *file : files)
    if (std::filesystem::exists(file))
      return file;
  return {};
}

class PhFontFallbackTest : public ::testing::Test {
protected:
  void SetUp() override {
    // Without serifs, with them, and one that is heavy: none has Japanese.
    ASSERT_NO_FATAL_FAILURE(
        open(_plain, firstOf({"C:/Windows/Fonts/arial.ttf",
                              "/System/Library/Fonts/Supplemental/Arial.ttf",
                              "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                              "/usr/share/fonts/TTF/DejaVuSans.ttf"})));
    if (IsSkipped())
      return;
    if (!phFaceWith(U'漢', _plain.look()) || _plain.hasGlyph(U'漢'))
      GTEST_SKIP() << "no other font on this computer has Japanese";
  }
  static void open(PhFontFace &face, const std::string &file) {
    if (file.empty())
      GTEST_SKIP() << "none of the fonts this goes by on this computer";
    ASSERT_TRUE(face.open(file));
  }
  static std::vector<int> fontsOf(const PhTextLayout &layout) {
    std::vector<int> fonts;
    for (const PhPositionedGlyph &glyph : layout.glyphs)
      fonts.push_back(glyph.font);
    return fonts;
  }
  PhFontFace _plain;
};

} // namespace

TEST_F(PhFontFallbackTest, ALetterTheFontHasNotIsOfAnother) {
  const PhTextLayout layout = phLayoutText(_plain, "Aあ漢 B");
  EXPECT_EQ(fontsOf(layout), (std::vector<int>{0, 1, 1, 0, 0}));
  ASSERT_EQ(layout.others.size(), 1u);
  const PhFontFace &other = *layout.others[0];
  EXPECT_EQ(&layout.faceOf(layout.glyphs[1], _plain), &other);
  EXPECT_EQ(&layout.faceOf(layout.glyphs[0], _plain), &_plain);
  EXPECT_EQ(layout.glyphs[1].glyph, other.glyphOf(U'あ'));
  EXPECT_EQ(layout.glyphs[2].glyph, other.glyphOf(U'漢'));
  float pen = 0.0f;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    EXPECT_NEAR(glyph.x, pen, 1e-4f) << glyph.cluster;
    EXPECT_FLOAT_EQ(glyph.y, 0.0f) << "on one line";
    pen += glyph.advance;
  }
  // As high as a text without them.
  const PhTextLayout latin = phLayoutText(_plain, "AB");
  EXPECT_FLOAT_EQ(layout.height, latin.height);
  EXPECT_FLOAT_EQ(layout.top, latin.top);
  EXPECT_TRUE(latin.others.empty());

  EXPECT_EQ(phFaceWith(U'漢', _plain.look()), layout.others[0]) << "kept open";
  EXPECT_NE(_plain.keyOf(PhGlyph{7}), other.keyOf(PhGlyph{7}));
}

TEST_F(PhFontFallbackTest, WhatNoFontHasIsABoxOfItsOwn) {
  const PhTextLayout layout = phLayoutText(_plain, "a\U0010FFFD");
  EXPECT_EQ(fontsOf(layout), (std::vector<int>{0, 0}));
  EXPECT_EQ(layout.glyphs[1].glyph, PhGlyph{});
  // Nor is what shows nothing looked for elsewhere.
  EXPECT_TRUE(phLayoutText(_plain, "a\u200Bb\u2060 \u00A0c").others.empty());
}

TEST_F(PhFontFallbackTest, TheOtherGoesWithTheFont) {
  const auto plain = phFaceWith(U'漢', _plain.look());
  PhFontFace serifs, bold;
  ASSERT_NO_FATAL_FAILURE(
      open(serifs, firstOf({"C:/Windows/Fonts/times.ttf",
                            "/System/Library/Fonts/Supplemental/Times New "
                            "Roman.ttf",
                            "/usr/share/fonts/truetype/dejavu/"
                            "DejaVuSerif.ttf"})));
  if (IsSkipped())
    return;
  EXPECT_FALSE(_plain.look().hasSerifs);
  EXPECT_TRUE(serifs.look().hasSerifs);
  EXPECT_EQ(_plain.look().weight, 400);
  if (PhFontSystem::find("", "Yu Mincho")->family == "Yu Mincho") {
    EXPECT_NE(phFaceWith(U'漢', serifs.look()), plain);
    EXPECT_TRUE(phFaceWith(U'漢', serifs.look())->look().hasSerifs);
  }
  ASSERT_NO_FATAL_FAILURE(
      open(bold, firstOf({"C:/Windows/Fonts/arialbd.ttf",
                          "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
                          "/usr/share/fonts/truetype/dejavu/"
                          "DejaVuSans-Bold.ttf"})));
  if (IsSkipped())
    return;
  EXPECT_EQ(bold.look().weight, 700);
  if (PhFontSystem::find("", "Yu Gothic", "Bold")->weight == 700)
    EXPECT_GE(phFaceWith(U'漢', bold.look())->look().weight, 600);
}

TEST_F(PhFontFallbackTest, AMarkIsOfTheFontOfItsLetter) {
  const PhTextLayout layout = phLayoutText(_plain, "か\u3099e\u0301");
  for (const PhPositionedGlyph &glyph : layout.glyphs)
    EXPECT_EQ(glyph.font, glyph.cluster < 2 ? 1 : 0) << glyph.cluster;
  // The two are one, which the font has.
  EXPECT_EQ(layout.glyphs[0].glyph, layout.others[0]->glyphOf(U'が'));
}

TEST_F(PhFontFallbackTest, LettersThatJoinDoSoInTheOtherFont) {
  PhFontFace without;
  ASSERT_NO_FATAL_FAILURE(
      open(without, firstOf({"C:/Windows/Fonts/georgia.ttf",
                             "/System/Library/Fonts/Supplemental/"
                             "Georgia.ttf"})));
  if (IsSkipped())
    return;
  ASSERT_FALSE(without.hasGlyph(U'\u0633'));
  const std::string word = "\u0633\u0644\u0627\u0645";
  const PhTextLayout layout = phLayoutText(without, "a " + word);
  ASSERT_EQ(layout.others.size(), 1u);
  const PhTextLayout own = phLayoutText(*layout.others[0], word);
  ASSERT_EQ(layout.glyphs.size(), own.glyphs.size() + 2);
  for (size_t i = 0; i < own.glyphs.size(); ++i) {
    EXPECT_EQ(layout.glyphs[i + 2].glyph, own.glyphs[i].glyph) << i;
    EXPECT_EQ(layout.glyphs[i + 2].cluster, own.glyphs[i].cluster + 2) << i;
  }
}

TEST_F(PhFontFallbackTest, LinesGoDownInBoth) {
  PhTextSettings settings;
  settings.isVertical = true;
  const PhTextLayout layout = phLayoutText(_plain, "あA漢", settings);
  EXPECT_EQ(fontsOf(layout), (std::vector<int>{1, 0, 1}));
  EXPECT_EQ(layout.glyphs[0].shape,
            (std::array<float, 4>{1.0f, 0.0f, 0.0f, 1.0f}));
  EXPECT_EQ(layout.glyphs[1].shape,
            (std::array<float, 4>{0.0f, -1.0f, 1.0f, 0.0f}));
  EXPECT_NEAR(layout.glyphs[0].advance, 1.0f, 1e-3f);
  EXPECT_LT(layout.glyphs[2].y, layout.glyphs[1].y);
}

TEST_F(PhFontFallbackTest, RubyDotsAndBracketsAreAsInTheOtherFont) {
  const PhRubyText text = phReadRuby("漢字《かんじ》と《《点》》");
  PhTextSettings settings;
  settings.rubies = text.rubies;
  settings.isVertical = true; // whose dots a Latin font has not
  const PhTextLayout layout = phLayoutText(_plain, text.text, settings);
  int rubies = 0;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    EXPECT_EQ(glyph.font, 1) << glyph.cluster;
    EXPECT_NE(glyph.glyph, PhGlyph{});
    rubies += glyph.isRuby;
  }
  EXPECT_EQ(rubies, 4);

  PhTextSettings closed;
  closed.closesUp = true;
  const PhFontFace &other = *layout.others[0];
  EXPECT_FLOAT_EQ(phLayoutText(_plain, "あ」「い", closed).width,
                  phLayoutText(other, "あ」「い", closed).width);
}

TEST_F(PhFontFallbackTest, ALayerDrawsEachLetterInItsFont) {
  PhSceneComposite scene;
  auto font = std::make_shared<PhFileFontResource>();
  font->setSourcePath(_plain.file());
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(
      PhRef<PhFontResource>(std::static_pointer_cast<PhFontResource>(font)));
  text->setFontSize(100);
  text->setText("Aあ");
  PhLayer *layer = scene.rootLayer()->createChild("Text");
  layer->addComponent(text);

  const PhTextLayout layout = phLayoutText(_plain, "Aあ");
  const size_t points = _plain.glyphMesh(U'A').vertices.size() +
                        layout.others[0]->glyphMesh(U'あ').vertices.size();
  text->onUpdateContent();
  const PhShape2d &shape = *text->shape();
  EXPECT_EQ(shape.vertices.size() / shape.floatsPerVertex(), points);

  // A line around them, and what they are made into as shapes.
  text->setOutlineWidth(4.0f);
  text->onUpdateContent();
  EXPECT_FALSE(text->overlays().empty());
  const PhVectorDocument drawing = text->drawing(true);
  EXPECT_EQ(drawing.root.children.size(), 3u) << "the lines, A and あ";
}

// One that is chosen for them, rather than one of the computer's.
class PhChosenFallbackTest : public PhFontFallbackTest {
protected:
  void SetUp() override {
    PhFontFallbackTest::SetUp();
    if (IsSkipped())
      return;
    const auto found = phFaceWith(U'漢', _plain.look());
    _chosen = std::make_shared<PhFileFontResource>();
    _chosen->setSourcePath(
        firstOf({"C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/msgothic.ttc",
                 "/System/Library/Fonts/ヒラギノ明朝 ProN.ttc",
                 "/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc"}));
    _chosen->load();
    if (!_chosen->isFaceReady() || _chosen->face()->file() == found->file())
      GTEST_SKIP() << "no second Japanese font on this computer";
  }
  static PhRef<PhFontResource> refTo(std::shared_ptr<PhFontResource> font) {
    return PhRef<PhFontResource>(std::move(font));
  }
  std::shared_ptr<PhFontResource> plain() const {
    auto font = std::make_shared<PhFileFontResource>();
    font->setSourcePath(_plain.file());
    return font;
  }
  std::shared_ptr<PhFileFontResource> _chosen;
};

TEST_F(PhChosenFallbackTest, IsAskedFirst) {
  ASSERT_FALSE(_chosen->face()->hasGlyph(U'\u0E01'));
  PhTextSettings settings;
  settings.fallback = _chosen->face();
  // A Thai letter neither has.
  const PhTextLayout layout = phLayoutText(_plain, "A漢\u0E01あ", settings);
  ASSERT_GE(layout.others.size(), 1u);
  EXPECT_EQ(layout.others[0], _chosen->face());
  if (phFaceWith(U'\u0E01', _plain.look())) {
    EXPECT_EQ(fontsOf(layout), (std::vector<int>{0, 1, 2, 1}));
  }

  // What cannot be opened is as none.
  settings.fallback = std::make_shared<PhFontFace>();
  EXPECT_EQ(phLayoutText(_plain, "漢", settings).others[0],
            phFaceWith(U'漢', _plain.look()));
}

TEST_F(PhChosenFallbackTest, ALayerGoesByIt) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Text");
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setFont(refTo(plain()));
  text->setText("Aあ漢");
  layer->addComponent(text);
  const auto vertices = [&] {
    text->onUpdateContent();
    return text->shape()->vertices;
  };
  const auto before = vertices();
  text->setFallbackFont(refTo(_chosen));
  const auto with = vertices();
  EXPECT_NE(with, before);
  EXPECT_EQ(with.size() / text->shape()->floatsPerVertex(),
            _plain.glyphMesh(U'A').vertices.size() +
                _chosen->face()->glyphMesh(U'あ').vertices.size() +
                _chosen->face()->glyphMesh(U'漢').vertices.size());
  // Another file in the same asset.
  const std::string file = _chosen->sourcePath();
  _chosen->setSourcePath(_plain.file());
  EXPECT_EQ(vertices(), before) << "has them as little as the font";
  _chosen->setSourcePath(file);
  EXPECT_EQ(vertices(), with);
  text->setFallbackFont({});
  EXPECT_EQ(vertices(), before);
}

TEST_F(PhChosenFallbackTest, ASolidTextGoesByIt) {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Text");
  node->createNodeComponent("TextComponent3d");
  auto *text = node->getComponent<PhTextComponent3d>();
  ASSERT_TRUE(text);
  text->setFont(refTo(plain()));
  text->setText("A漢");
  double now = 0.0;
  const auto drawn = [&] {
    scene.advanceContent(now += 0.1);
    return node->getComponent<PhMeshComponent3d>()->drawnMesh()->mesh();
  };
  const auto before = drawn();
  text->setFallbackFont(refTo(_chosen));
  const auto with = drawn();
  EXPECT_NE(with, before);
  EXPECT_NE(with->vertices().size(), before->vertices().size());
  EXPECT_EQ(drawn(), with) << "nothing changed";
  text->setFallbackFont({});
  EXPECT_EQ(drawn()->vertices().size(), before->vertices().size());
}

// Hundreds of other characters at once, as in a text that is pasted.
TEST_F(PhFontFallbackTest, ManyLettersAreFoundInNoTime) {
  std::string text;
  for (char32_t letter = 0x4E00; letter < 0x4E00 + 1500; ++letter)
    text += {static_cast<char>(0xE0 | letter >> 12),
             static_cast<char>(0x80 | (letter >> 6 & 0x3F)),
             static_cast<char>(0x80 | (letter & 0x3F))};
  const auto begin = std::chrono::steady_clock::now();
  const PhTextLayout layout = phLayoutText(_plain, text);
  const std::chrono::duration<double> took =
      std::chrono::steady_clock::now() - begin;
  EXPECT_LT(took.count(), 5.0);
}

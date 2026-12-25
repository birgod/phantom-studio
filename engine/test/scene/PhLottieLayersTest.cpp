#include <animation/PhTimeline.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
#include <core/PhBase64.hpp>
#include <core/PhGradient.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/font/PhSystemFontResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLottieLayers.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextPathLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a Lottie animation is made of as layers and keys to edit. That they look
// the same is PhLottieLayersRenderTest's.
namespace {

using Track = PhTimelineTrackKind;

// Of 100 x 100, two seconds of 10 frames each. `more` has what else the file
// has, with a comma after it.
std::string fileOf(const std::string &layers, const std::string &more = {}) {
  return R"({"fr":10,"ip":0,"op":20,"w":100,"h":100,)" + more +
         R"("layers":[)" + layers + "]}";
}
// `more`: a comma and what else it has.
std::string layerOf(const std::string &name, const std::string &by,
                    const std::string &shapes, const std::string &more = {}) {
  return R"({"ty":4,"nm":")" + name + R"(","ip":0,"op":20,"st":0,"ks":{)" + by +
         R"(},"shapes":[)" + shapes + "]" + more + "}";
}
const std::string kBox =
    R"({"ty":"rc","nm":"Box","p":{"k":[0,0]},"s":{"k":[20,10]},"r":{"k":0}})";
const std::string kRed = R"({"ty":"fl","c":{"k":[1,0,0]},"o":{"k":100}})";
const std::string kLine =
    R"({"ty":"st","c":{"k":[0,0,1]},"o":{"k":100},"w":{"k":4}})";
const std::string kMiddle = R"("p":{"k":[50,50]})";
std::string groupOf(const std::string &items, const std::string &by) {
  return R"({"ty":"gr","nm":"Group","it":[)" + items + R"(,{"ty":"tr",)" + by +
         "}]}";
}

PhLottieLayers::Made made(const std::string &file,
                          PhLottieLayers::How how = {}) {
  how.size = {100.0f, 100.0f};
  return PhLottieLayers::make(file, how);
}

const PhAnimationTrack *trackOf(const PhTimeline &timeline,
                                const PhObject &object,
                                const std::string &property) {
  for (const PhTimelineTrack &track : timeline.tracks())
    if (track.kind == Track::Animation && track.target == object.id())
      for (const PhTimelineClip &clip : track.clips)
        for (const PhAnimationTrack &each : clip.animation.tracks())
          if (each.path() == property)
            return &each;
  return nullptr;
}
size_t keysOf(const PhLottieLayers::Made &made, const PhObject &object,
              const std::string &property) {
  const auto *track = trackOf(made.timeline, object, property);
  return track ? track->channels().front().keyCount() : 0;
}

// The first font there is, by the name "F" in the files. `more` as in fileOf.
std::string textFileOf(const std::string &layers, const std::string &more = {},
                       const std::string &font = {}) {
  const auto found = PhFontSystem::find("", "Arial", "Regular");
  const std::string listed = !font.empty()
                                 ? font
                                 : R"("fFamily":")" + found->family +
                                       R"(","fStyle":")" + found->style + "\"";
  return fileOf(layers,
                R"("fonts":{"list":[{"fName":"F",)" + listed + "}]}," + more);
}
// `document`: its "k". `more`: a comma and what else the text has.
std::string textOf(const std::string &by, const std::string &document,
                   const std::string &more = {}) {
  return R"({"ty":5,"nm":"Title","ip":0,"op":20,"st":0,"ks":{)" + by +
         R"(},"t":{"d":{"k":)" + document + "}" + more + "}}";
}
std::string saying(const std::string &text, const std::string &more = {}) {
  return R"({"f":"F","s":20,"fc":[1,0,0],"j":0,"t":")" + text + "\"" + more +
         "}";
}
std::string always(const std::string &text, const std::string &more = {}) {
  return R"([{"t":0,"s":)" + saying(text, more) + "}]";
}

class PhLottieTexts : public ::testing::Test {
protected:
  void SetUp() override {
    if (!PhFontSystem::find("", "Arial", "Regular"))
      GTEST_SKIP() << "no fonts on this computer";
  }
};

} // namespace

TEST_F(PhLottieTexts, ATextIsATextWhereItsFirstLineIs) {
  const auto all = made(textFileOf(
      textOf(kMiddle, always("One\\rTwo\\r", R"(,"tr":100,"lh":30,"ls":5)"))));
  EXPECT_TRUE(all.notes.empty());
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &layer = *all.layers[0];
  EXPECT_EQ(layer.name(), "Title");
  EXPECT_EQ(layer.childCount(), 0u);
  EXPECT_TRUE(layer.getComponent<PhRendererLayerComponent>());
  auto *text = layer.getComponent<PhTextLayerComponent>();
  ASSERT_TRUE(text);
  EXPECT_EQ(text->text(), "One\nTwo");
  EXPECT_EQ(text->fontSize(), 20);
  EXPECT_EQ(text->color(), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_FLOAT_EQ(text->letterSpacing(), 0.1f);
  EXPECT_TRUE(dynamic_cast<PhSystemFontResource *>(text->font().get()));
  const PhFontMetrics metrics = text->font()->face()->metrics();
  EXPECT_NEAR(text->lineSpacing() * metrics.lineHeight * 20.0f, 30.0f, 1e-3f);
  // Its corner is over where it is written by as much as letters are high, and
  // is what it keeps as it gets longer.
  EXPECT_EQ(layer.pivot(), PhVector2f(0.0f, 1.0f));
  EXPECT_NEAR(layer.position().x(), 0.0f, 1e-3f);
  EXPECT_NEAR(layer.position().y(), metrics.ascent * 20.0f + 5.0f, 1e-3f);
  const PhVector2f before = layer.position();
  text->setText("One\nTwo\nThree");
  EXPECT_EQ(layer.position(), before);
  EXPECT_EQ(layer.pivot(), PhVector2f(0.0f, 1.0f));
}

TEST_F(PhLottieTexts, SidesSizesAndCapitals) {
  using Align = PhTextAlign;
  for (const auto &[side, align, pivot] : {std::tuple{"1", Align::Right, 1.0f},
                                           {"2", Align::Center, 0.5f},
                                           {"0", Align::Left, 0.0f},
                                           {"3", Align::Left, 0.0f}}) {
    std::string said = always("Wide");
    said.replace(said.find(R"("j":0)"), 5, std::string(R"("j":)") + side);
    const auto all = made(textFileOf(textOf(kMiddle, said)));
    ASSERT_EQ(all.layers.size(), 1u);
    EXPECT_EQ(all.layers[0]->getComponent<PhTextLayerComponent>()->align(),
              align);
    EXPECT_FLOAT_EQ(all.layers[0]->pivot().x(), pivot);
    EXPECT_NEAR(all.layers[0]->position().x(), 0.0f, 1e-3f);
  }
  // A size between two whole ones, on a layer that is scaled itself.
  std::string said = always("ab \u00e9", R"(,"ca":1)");
  said.replace(said.find(R"("s":20)"), 6, R"("s":10.4)");
  const auto all = made(textFileOf(
      textOf(kMiddle + R"(,"s":{"k":[200,200]},"r":{"k":90})", said)));
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &layer = *all.layers[0];
  auto *text = layer.getComponent<PhTextLayerComponent>();
  ASSERT_TRUE(text) << "one layer";
  EXPECT_EQ(text->text(), "AB \u00c9");
  EXPECT_EQ(text->fontSize(), 10);
  EXPECT_NEAR(layer.scale().x(), 2.08f, 1e-4f);
  EXPECT_NEAR(layer.rotation(), -90.0f, 1e-3f);
  EXPECT_NEAR(layer.position().x(),
              text->font()->face()->metrics().ascent * 20.8f, 1e-3f);
  EXPECT_NEAR(layer.position().y(), 0.0f, 1e-3f);
}

TEST_F(PhLottieTexts, ABoxBreaksItsLines) {
  const auto linesIn = [](const std::string &text, int width,
                          const std::string &chars = {}) {
    const auto all = made(textFileOf(
        textOf(kMiddle, always(text, R"(,"ps":[-40,-30],"sz":[)" +
                                         std::to_string(width) + ",60]")),
        chars));
    return all.layers.empty()
               ? std::string()
               : all.layers[0]->getComponent<PhTextLayerComponent>()->text();
  };
  EXPECT_EQ(linesIn("aaaa bbbb cccc", 500), "aaaa bbbb cccc");
  EXPECT_EQ(linesIn("aaaa bbbb cccc", 70), "aaaa\nbbbb\ncccc");
  EXPECT_EQ(linesIn("a\\rbbbb cccc", 70), "a\nbbbb\ncccc");
  const std::string broken = linesIn("aaaaaaaaaaaaaaaa", 70);
  EXPECT_NE(broken.find('\n'), std::string::npos);
  EXPECT_EQ(std::ranges::count(broken, 'a'), 16);
  // Nothing fits, and there is one on each line.
  EXPECT_EQ(linesIn("abc", 1), "a\nb\nc");
  // As wide as the file says its own letters are.
  const auto found = PhFontSystem::find("", "Arial", "Regular");
  const std::string own =
      R"("fFamily":")" + found->family + R"(","style":")" + found->style + "\"";
  const auto narrow = [&](const char *letter) {
    return std::string(R"({"ch":")") + letter + R"(","w":5,)" + own + "}";
  };
  EXPECT_EQ(linesIn("aaaa bbbb", 70,
                    R"("chars":[)" + narrow("a") + "," + narrow("b") + "],"),
            "aaaa bbbb");
}

TEST_F(PhLottieTexts, EachThingItSaysHasItsTime) {
  const std::string said = R"([{"t":0,"s":)" + saying("One") +
                           R"(},{"t":5,"s":)" + saying("One") +
                           R"(},{"t":10,"s":)" + saying("Two") +
                           R"(},{"t":15,"s":)" + saying(" ") + "}]";
  const auto all = made(textFileOf(textOf(kMiddle, said)));
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &title = *all.layers[0];
  ASSERT_EQ(title.childCount(), 2u) << "the same again is the same";
  EXPECT_TRUE(title.getChild(0)->isActive());
  EXPECT_FALSE(title.getChild(1)->isActive());
  std::vector<std::pair<double, double>> times;
  for (const PhTimelineTrack &track : all.timeline.tracks())
    if (track.kind == Track::Activation)
      for (const PhTimelineClip &clip : track.clips)
        times.emplace_back(clip.start, clip.start + clip.duration);
  std::ranges::sort(times);
  ASSERT_EQ(times.size(), 2u);
  EXPECT_NEAR(times[0].second, 1.0, 1e-3);
  EXPECT_NEAR(times[1].first, 1.0, 1e-9);
  EXPECT_NEAR(times[1].second, 1.5, 1e-3);
}

TEST_F(PhLottieTexts, AnOpenTextSaysWhatItIsGiven) {
  std::string layer = textOf(kMiddle, always("Own"));
  layer.replace(layer.find(R"("d":{)"), 5, R"("d":{"sid":"title",)");
  const std::string slots =
      R"("slots":{"title":{"p":{"k":)" + always("Slot") + "}}},";
  const auto textIn = [](const PhLottieLayers::Made &all) {
    return all.layers.empty()
               ? std::string()
               : all.layers[0]->getComponent<PhTextLayerComponent>()->text();
  };
  EXPECT_EQ(textIn(made(textFileOf(layer))), "Own");
  EXPECT_EQ(textIn(made(textFileOf(layer, slots))), "Slot");
  PhLottieLayers::How how;
  how.values["title"] = std::string("Given");
  EXPECT_EQ(textIn(made(textFileOf(layer, slots), how)), "Given");
}

TEST_F(PhLottieTexts, WhatMovesLettersIsATextAnimator) {
  const std::string moved =
      R"(,"a":[{"s":{"t":0,"b":2,"sh":1,"r":1,"s":{"a":1,"k":[{"t":0,"s":[0]},)"
      R"({"t":10,"s":[100]}]},"e":{"k":100},"sm":{"k":0}},"a":{"o":{"k":0},)"
      R"("p":{"k":[4,10]},"r":{"k":30},"s":{"k":[50,50]},"t":{"k":3},)"
      R"("fc":{"k":[0,0,1]}}},)"
      R"({"s":{"b":3,"sh":2,"r":2,"s":{"k":1},"e":{"k":2}},"a":{"o":{"k":50}}}])";
  const auto all = made(textFileOf(textOf(kMiddle, always("ab cd ef"), moved)));
  EXPECT_TRUE(all.notes.empty()) << all.notes.front();
  ASSERT_EQ(all.layers.size(), 1u);
  using Animator = PhTextAnimatorLayerComponent;
  const auto animators = all.layers[0]->getComponents<Animator>();
  ASSERT_EQ(animators.size(), 2u);
  const Animator &first = *animators[0], &second = *animators[1];
  EXPECT_EQ(first.selection(), Animator::Selection::Range);
  EXPECT_EQ(first.unit(), Animator::Unit::Letters);
  EXPECT_FLOAT_EQ(first.smoothness(), 0.0f);
  EXPECT_FLOAT_EQ(first.opacity(), 0.0f);
  EXPECT_EQ(first.position(), PhVector2f(4.0f, -10.0f));
  EXPECT_FLOAT_EQ(first.rotation(), -30.0f);
  EXPECT_EQ(first.scale(), PhVector2f(0.5f, 0.5f));
  EXPECT_EQ(first.anchor(), PhVector2f(0.5f, 0.0f));
  EXPECT_FLOAT_EQ(first.letterSpacing(), 3.0f);
  EXPECT_TRUE(first.recolors());
  EXPECT_EQ(first.color(), PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const auto *start = trackOf(all.timeline, first, "start");
  ASSERT_TRUE(start);
  EXPECT_NEAR(start->channels()[0].keys().back().value, 1.0, 1e-9);
  EXPECT_NEAR(start->channels()[0].keys().back().time, 1.0, 1e-9);
  // The second of three words.
  EXPECT_EQ(second.unit(), Animator::Unit::Words);
  EXPECT_EQ(second.falloff(), Animator::Falloff::RampUp);
  EXPECT_NEAR(second.start(), 1.0f / 3.0f, 1e-5f);
  EXPECT_NEAR(second.end(), 2.0f / 3.0f, 1e-5f);
}

TEST_F(PhLottieTexts, FontsComeWithTheFileOrAreTheNearest) {
  const auto fontOf = [](const PhLottieLayers::Made &all) {
    return all.layers.empty() ? std::shared_ptr<PhFontResource>()
                              : all.layers[0]
                                    ->getComponent<PhTextLayerComponent>()
                                    ->font()
                                    .shared();
  };
  const std::string layer = textOf(kMiddle, always("Abc"));
  const auto other = made(
      textFileOf(layer, {}, R"("fFamily":"No Such Font","fStyle":"Regular")"));
  ASSERT_TRUE(fontOf(other));
  EXPECT_TRUE(fontOf(other)->isFaceReady());
  ASSERT_EQ(other.notes.size(), 1u);
  EXPECT_NE(other.notes[0].find("No Such Font"), std::string::npos);

  // In it, or beside it.
  const auto found = PhFontSystem::find("", "Arial", "Regular");
  std::ifstream in(found->file, std::ios::binary);
  const std::string bytes{std::istreambuf_iterator<char>(in), {}};
  if (found->index != 0 || bytes.empty())
    GTEST_SKIP() << "no font in a file of its own";
  const auto within =
      made(textFileOf(layer, {},
                      R"("fFamily":"Mine","fPath":"data:font/ttf;base64,)" +
                          phBase64Encode(bytes) + "\""));
  EXPECT_TRUE(within.notes.empty());
  const auto mine =
      std::dynamic_pointer_cast<PhFileFontResource>(fontOf(within));
  ASSERT_TRUE(mine);
  EXPECT_TRUE(mine->isFaceReady());

  const auto folder =
      std::filesystem::temp_directory_path() / "PhLottieLayersTestFonts";
  std::filesystem::create_directories(folder / "font");
  std::ofstream(folder / "font" / "Mine.ttf", std::ios::binary) << bytes;
  PhLottieLayers::How how;
  how.folder = folder.string();
  const auto at = [&](const std::string &path) {
    return std::dynamic_pointer_cast<PhFileFontResource>(fontOf(made(
        textFileOf(layer, {}, R"("fFamily":"Mine","fPath":")" + path + "\""),
        how)));
  };
  EXPECT_TRUE(at("font/Mine.ttf"));
  EXPECT_FALSE(at("font/Other.ttf"));
  how.folder = (folder / "font").string();
  EXPECT_FALSE(at("../font/Mine.ttf")) << "not outside of its folder";
  std::filesystem::remove_all(folder);
}

TEST_F(PhLottieTexts, OutlinesAreThoseOfTheText) {
  const auto textIn = [](const PhLottieLayers::Made &all) {
    return all.layers.empty()
               ? nullptr
               : all.layers[0]->getComponent<PhTextLayerComponent>();
  };
  const std::string line = R"(,"sc":[0,0,1],"sw":3)";
  auto all = made(textFileOf(textOf(
      kMiddle, always("Abc", line),
      R"(,"a":[{"s":{},"a":{"sc":{"k":[1,0,0]},"so":{"k":50},"fo":{"k":0}}}])")));
  EXPECT_TRUE(all.notes.empty()) << all.notes.front();
  const auto *text = textIn(all);
  ASSERT_TRUE(text);
  EXPECT_NEAR(text->outlineWidth() * all.layers[0]->scale().x(), 3.0f, 1e-4f);
  EXPECT_EQ(text->outlineColor(), PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  EXPECT_EQ(text->outlineJoin(), PhTextLayerComponent::Join::Round);
  EXPECT_FALSE(text->outlineBehind()) << "over them, if nothing is said";
  const auto *animator =
      all.layers[0]->getComponent<PhTextAnimatorLayerComponent>();
  ASSERT_TRUE(animator);
  EXPECT_TRUE(animator->recolorsOutline());
  EXPECT_EQ(animator->outlineColor(), PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  EXPECT_TRUE(animator->recolors());
  EXPECT_FLOAT_EQ(animator->color().a, 0.0f);
  EXPECT_EQ(animator->color().r, text->color().r);
  EXPECT_FLOAT_EQ(animator->opacity(), 1.0f);

  all =
      made(textFileOf(textOf(kMiddle, always("Abc", line + R"(,"of":false)"))));
  ASSERT_TRUE(textIn(all));
  EXPECT_TRUE(textIn(all)->outlineBehind());
  // One of no width is none.
  all = made(
      textFileOf(textOf(kMiddle, always("Abc", R"(,"sc":[0,0,1],"sw":0)"))));
  ASSERT_TRUE(textIn(all));
  EXPECT_FLOAT_EQ(textIn(all)->outlineWidth(), 0.0f);
}

TEST_F(PhLottieTexts, ATextRunsAlongAMaskOfItsLayer) {
  std::string layer = textOf(
      kMiddle, always("Along", R"(,"ls":4)"),
      R"(,"p":{"m":0,"f":{"a":1,"k":[{"t":0,"s":[0]},{"t":10,"s":[30]}]},)"
      R"("l":{"k":-5},"a":{"k":0},"p":{"k":0},"r":{"k":1}})");
  layer.replace(layer.find(R"("ip":0)"), 0,
                R"("masksProperties":[{"mode":"n","nm":"Way","pt":{"k":)"
                R"({"c":false,"v":[[-40,0],[40,10]],"i":[[0,0],[0,0]],)"
                R"("o":[[0,0],[0,0]]}},"o":{"k":100}}],)");
  const auto all = made(textFileOf(layer));
  EXPECT_TRUE(all.notes.empty()) << all.notes.front();
  EXPECT_FALSE(all.page && all.layers.empty());
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &around = *all.layers[0];
  ASSERT_EQ(around.childCount(), 2u);
  const PhLayer &path = *around.getChild(0), &text = *around.getChild(1);
  EXPECT_EQ(path.name(), "Way");
  const auto *shape = path.getComponent<PhShapeLayerComponent>();
  ASSERT_TRUE(shape);
  EXPECT_EQ(shape->fill(), PhShapeLayerComponent::Fill::None);
  EXPECT_FLOAT_EQ(shape->lineWidth(), 0.0f) << "it is not seen";
  EXPECT_FALSE(shape->closed());
  const auto *along = text.getComponent<PhTextPathLayerComponent>();
  ASSERT_TRUE(along);
  EXPECT_EQ(along->path().get(), &path);
  EXPECT_TRUE(along->reversed());
  EXPECT_FALSE(along->perpendicular());
  EXPECT_FALSE(along->justified());
  EXPECT_FLOAT_EQ(along->endMargin(), -5.0f);
  EXPECT_FLOAT_EQ(along->distance(), 4.0f);
  const auto *track = trackOf(all.timeline, *along, "startMargin");
  ASSERT_TRUE(track);
  EXPECT_NEAR(track->channels()[0].keys().back().value, 30.0, 1e-4);
}

TEST_F(PhLottieTexts, WhatATextCannotHaveIsSaid) {
  const auto all = made(textFileOf(textOf(
      kMiddle, always("Abc", R"(,"ca":2)"),
      R"(,"p":{"m":0},"a":[{"s":{"t":1},"a":{}},{"s":{},"a":{"sk":{"k":9}}}])")));
  ASSERT_EQ(all.layers.size(), 1u);
  EXPECT_EQ(all.notes.size(), 4u);
  // Nor is anything made of what is no text.
  for (const char *document :
       {"[]", "{}", "3", R"([{"t":0}])", R"([{"t":0,"s":{"t":"a","s":-3}}])",
        R"([{"t":0,"s":{"t":"a","s":1e30}}])", R"([{"t":0,"s":{"s":10}}])"})
    EXPECT_TRUE(made(textFileOf(textOf(kMiddle, document))).layers.empty())
        << document;
}

TEST(PhLottieLayers, ALayerIsALayerWithTheKeysOfTheFile) {
  const auto all = made(fileOf(
      layerOf("Ball",
              R"("p":{"a":1,"k":[{"t":0,"s":[20,50],"i":{"x":0.2,"y":1},)"
              R"("o":{"x":0.8,"y":0}},{"t":10,"s":[80,50],"h":1},)"
              R"({"t":15,"s":[50,50]}]})",
              kBox + "," + kRed)));
  ASSERT_EQ(all.layers.size(), 1u);
  EXPECT_TRUE(all.notes.empty());
  EXPECT_FALSE(all.page);
  const PhLayer &ball = *all.layers[0];
  EXPECT_EQ(ball.name(), "Ball");
  const auto *shape = ball.getComponent<PhShapeLayerComponent>();
  ASSERT_TRUE(shape) << "the layer, its group and the box are one";
  EXPECT_EQ(shape->kind(), PhShapeLayerComponent::Kind::Rectangle);
  EXPECT_EQ(shape->fillColor(), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_NEAR(ball.size().x(), 20.0f, 1e-4f);
  EXPECT_NEAR(ball.position().x(), -30.0f, 1e-4f);
  EXPECT_NEAR(ball.position().y(), 0.0f, 1e-4f);

  EXPECT_NEAR(all.timeline.duration(), 2.0, 1e-9);
  const auto *track = trackOf(all.timeline, ball, "position");
  ASSERT_TRUE(track);
  const auto &keys = track->channels()[0].keys();
  ASSERT_EQ(keys.size(), 3u);
  EXPECT_NEAR(keys[1].time, 1.0, 1e-9);
  EXPECT_NEAR(keys[1].value, 30.0, 1e-4);
  EXPECT_EQ(keys[0].interp, PhKeyInterp::Handles);
  EXPECT_NEAR(keys[0].ease.leave.x(), 0.8f, 1e-5f);
  EXPECT_NEAR(keys[0].ease.arrive.y(), 1.0f, 1e-5f);
  EXPECT_EQ(keys[1].interp, PhKeyInterp::Constant);
  EXPECT_EQ(track->channels()[1].keyCount(), 1u) << "it stays at its height";
}

// Many files have a key on every frame, whether something happens or not.
TEST(PhLottieLayers, KeysThatSayNothingAreLeftOut) {
  std::string line, held;
  for (int i = 0; i <= 20; ++i) {
    const std::string at = (i ? R"(,{"t":)" : R"({"t":)") + std::to_string(i);
    line += at + R"(,"s":[)" + std::to_string(20 + i) + ",50]}";
    held += at + R"(,"h":1,"s":[)" + (i < 7 ? "100" : "40") + "]}";
  }
  const auto all = made(fileOf(layerOf(
      "A",
      R"("p":{"a":1,"k":[)" + line + R"(]},"o":{"a":1,"k":[)" + held + "]}",
      kBox + "," + kRed)));
  ASSERT_EQ(all.layers.size(), 1u);
  EXPECT_EQ(keysOf(all, *all.layers[0], "position"), 2u);
  EXPECT_EQ(keysOf(all, *all.layers[0], "opacity"), 2u);
}

// The opacity of a layer without a picture is nothing to those in it.
TEST(PhLottieLayers, WhatFadesIsFadedAsOne) {
  const std::string fade =
      R"("s":{"k":[50,80]},"r":{"k":10},"o":{"a":1,"k":[{"t":0,"s":[100]},)"
      R"({"t":10,"s":[0]}]},)" +
      kMiddle;
  const std::string turned = R"("r":{"k":30},"s":{"k":[100,50]})";
  // One shape is faded itself, in whatever it lies.
  auto all =
      made(fileOf(layerOf("A", fade, groupOf(kBox + "," + kRed, turned))));
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer *one = all.layers[0].get();
  ASSERT_EQ(one->childCount(), 1u);
  EXPECT_EQ(keysOf(all, *one, "opacity"), 0u);
  EXPECT_EQ(keysOf(all, *one->getChild(0), "opacity"), 2u);
  EXPECT_FALSE(one->getComponent<PhGroupLayerComponent>());
  // Two are one picture.
  all = made(fileOf(layerOf("A", fade,
                            groupOf(kBox + "," + kRed, turned) + "," +
                                groupOf(kBox + "," + kRed, kMiddle))));
  ASSERT_EQ(all.layers.size(), 1u);
  EXPECT_EQ(keysOf(all, *all.layers[0], "opacity"), 2u);
  EXPECT_TRUE(all.layers[0]->getComponent<PhGroupLayerComponent>());
}

TEST(PhLottieLayers, WhatIsMovedByALayerLiesInIt) {
  const std::string shape = kBox + "," + kRed;
  // From the front: B on A, and C by itself.
  const std::string b = layerOf("B", "", shape, R"(,"ind":2,"parent":1)"),
                    a = layerOf("A", kMiddle + R"(,"r":{"k":20})", shape,
                                R"(,"ind":1)"),
                    c = layerOf("C", kMiddle, shape, R"(,"ind":3)");
  auto all = made(fileOf(b + "," + a + "," + c));
  ASSERT_EQ(all.layers.size(), 2u);
  EXPECT_EQ(all.layers[0]->name(), "C");
  EXPECT_EQ(all.layers[1]->name(), "A");
  EXPECT_EQ(all.layers[1]->childCount(), 2u);
  // C is drawn between them.
  all = made(fileOf(b + "," + c + "," + a));
  ASSERT_EQ(all.layers.size(), 3u);
  EXPECT_NEAR(all.layers[2]->rotation(), -20.0f, 1e-4f);
}

TEST(PhLottieLayers, ModifiersAreComponents) {
  const auto all = made(fileOf(layerOf(
      "A", kMiddle,
      kBox + "," + kLine +
          R"(,{"ty":"rd","r":{"k":3}},{"ty":"tm","s":{"k":0},"e":{"k":50},)"
          R"("o":{"k":90},"m":1},{"ty":"rp","c":{"k":3},"o":{"k":0},"m":1,)"
          R"("tr":{"p":{"k":[25,0]},"a":{"k":[0,0]},"s":{"k":[100,100]},)"
          R"("r":{"k":0},"so":{"k":100},"eo":{"k":50}}})")));
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer &layer = *all.layers[0];
  // Those that come after the line in the file do nothing to it: they are of
  // the outlines, and those are in all of them.
  const auto *round = layer.getComponent<PhShapeRoundLayerComponent>();
  const auto *trim = layer.getComponent<PhShapeTrimLayerComponent>();
  const auto *copies = layer.getComponent<PhShapeRepeaterLayerComponent>();
  ASSERT_TRUE(round && trim && copies);
  EXPECT_TRUE(round->alongSides());
  EXPECT_FLOAT_EQ(round->radius(), 3.0f);
  EXPECT_FLOAT_EQ(trim->end(), 0.5f);
  EXPECT_FLOAT_EQ(trim->offset(), 0.25f);
  EXPECT_FLOAT_EQ(copies->move().x(), 25.0f);
  EXPECT_FLOAT_EQ(copies->endOpacity(), 0.5f);
}

TEST(PhLottieLayers, MattesMasksAndCompositionsHaveTheirTime) {
  const std::string shape = kBox + "," + kRed;
  auto all = made(fileOf(layerOf("M", kMiddle, shape, R"(,"td":1)") + "," +
                         layerOf("A", kMiddle, shape, R"(,"tt":2)")));
  ASSERT_EQ(all.layers.size(), 1u);
  const auto *group = all.layers[0]->getComponent<PhGroupLayerComponent>();
  ASSERT_TRUE(group && group->matteLayer());
  EXPECT_EQ(group->matteMode(),
            PhGroupLayerComponent::MatteMode::InvertedAlpha);

  // Half as fast, from the fifth frame on: its layer of 2 to 6 is there from
  // 9 to 17.
  std::string inner = layerOf("In", kMiddle, shape);
  inner.replace(inner.find(R"("ip":0,"op":20)"), 14, R"("ip":2,"op":6)");
  all = made(fileOf(R"({"ty":0,"nm":"Comp","refId":"c","ip":0,"op":20,"st":5,)"
                    R"("sr":2,"w":100,"h":100,"ks":{}})",
                    R"("assets":[{"id":"c","layers":[)" + inner + "]}],"));
  ASSERT_EQ(all.layers.size(), 1u);
  const auto &tracks = all.timeline.tracks();
  const auto there =
      std::ranges::find(tracks, Track::Activation, &PhTimelineTrack::kind);
  ASSERT_NE(there, tracks.end());
  ASSERT_EQ(there->clips.size(), 1u);
  EXPECT_NEAR(there->clips[0].start, 0.9, 1e-4);
  EXPECT_NEAR(there->clips[0].duration, 0.8, 1e-4);
}

TEST(PhLottieLayers, SaysWhatIsLeftOutAndRefusesWhatIsNone) {
  const auto all = made(fileOf(
      R"({"ty":2,"nm":"T","ip":0,"op":20,"ks":{}},)" +
      layerOf("A", kMiddle, kBox + "," + kRed + R"(,{"ty":"mm","mm":1})")));
  EXPECT_EQ(all.layers.size(), 1u);
  EXPECT_EQ(all.notes.size(), 2u);
  for (const char *file :
       {"", "[]", "{", "{\"layers\":[]}", "{\"fr\":0,\"op\":1,\"w\":1}"})
    EXPECT_TRUE(made(file).layers.empty()) << file;
  EXPECT_TRUE(made(fileOf("")).layers.empty());
  // One that holds itself ends.
  const std::string itself =
      R"({"ty":0,"refId":"c","ip":0,"op":20,"w":100,"h":100,"ks":{}})";
  EXPECT_TRUE(made(fileOf(itself, R"("assets":[{"id":"c","layers":[)" + itself +
                                      "]}],"))
                  .layers.empty());
  std::string many;
  for (size_t i = 0; i <= PhShapeLayers::kMostLayers; ++i)
    many += (i ? "," : "") + layerOf("A", kMiddle, kBox + "," + kRed);
  EXPECT_TRUE(made(fileOf(many)).isTooMuch);
}

// Teeth in a mouth: the mouth's own colour is the last in its list, and so
// under the teeth, while its line is over them.
TEST(PhLottieLayers, APaintBelowAGroupIsUnderIt) {
  const std::string white = R"({"ty":"fl","c":{"k":[1,1,1]},"o":{"k":100}})";
  const std::string teeth = groupOf(kBox + "," + white, R"("p":{"k":[0,0]})");
  auto all = made(fileOf(layerOf(
      "Mouth", kMiddle, kBox + "," + kLine + "," + teeth + "," + kRed)));
  ASSERT_EQ(all.layers.size(), 1u);
  const PhLayer *mouth = all.layers[0].get();
  ASSERT_EQ(mouth->childCount(), 3u);
  const auto *lowest =
      mouth->getChild(0)->getComponent<PhShapeLayerComponent>();
  const auto *highest =
      mouth->getChild(2)->getComponent<PhShapeLayerComponent>();
  ASSERT_TRUE(lowest && highest);
  EXPECT_EQ(lowest->fillColor(), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_FLOAT_EQ(lowest->lineWidth(), 0.0f);
  EXPECT_EQ(mouth->getChild(1)->name(), "Group");
  EXPECT_FLOAT_EQ(highest->lineWidth(), 4.0f);
  EXPECT_EQ(highest->fill(), PhShapeLayerComponent::Fill::None);

  // With both below, or both above, it is one shape as ever.
  for (const auto &[items, at] :
       {std::pair{kBox + "," + teeth + "," + kLine + "," + kRed, size_t{0}},
        std::pair{kBox + "," + kLine + "," + kRed + "," + teeth, size_t{1}}}) {
    all = made(fileOf(layerOf("Mouth", kMiddle, items)));
    ASSERT_EQ(all.layers.size(), 1u);
    ASSERT_EQ(all.layers[0]->childCount(), 2u);
    const auto *one =
        all.layers[0]->getChild(at)->getComponent<PhShapeLayerComponent>();
    ASSERT_TRUE(one);
    EXPECT_EQ(one->fillColor(), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    EXPECT_FLOAT_EQ(one->lineWidth(), 4.0f);
  }
}

TEST(PhLottieLayers, AnOpenGradientIsTheOneItIsGiven) {
  const auto gradientOf = [](const std::string &g,
                             const PhLottieLayers::How &how) {
    const auto all =
        made(fileOf(layerOf("Sky", kMiddle,
                            kBox +
                                R"(,{"ty":"gf","t":1,"o":{"k":100},"s":{"k":[)"
                                R"(0,0]},"e":{"k":[10,0]},"g":)" +
                                g + "}")),
             how);
    const PhLayer *sky = all.layers.at(0).get();
    while (!sky->getComponent<PhShapeLayerComponent>() && sky->childCount())
      sky = sky->getChild(0);
    return sky->getComponent<PhShapeLayerComponent>()->fillGradient();
  };
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), blue(0.0f, 0.0f, 1.0f, 1.0f);
  // Two at one place are a hard edge.
  const PhGradient own({{0.0f, red}, {0.5f, red}, {0.5f, blue}});
  const PhGradient given(
      {{0.0f, blue}, {1.0f, PhColor(1.0f, 1.0f, 0.0f, 0.5f)}});
  const std::string numbers = R"("k":[0,1,0,0,0.5,1,0,0,0.5,0,0,1])";
  PhLottieLayers::How set, wrong;
  set.values["sky"] = given.toPlain();
  wrong.values["sky"] = PhVariant(1.0);
  for (const std::string &g :
       {R"({"p":3,"sid":"sky","k":{)" + numbers + "}}",
        R"({"p":3,"k":{"sid":"sky",)" + numbers + "}}"}) {
    EXPECT_EQ(gradientOf(g, {}), own) << g;
    EXPECT_EQ(gradientOf(g, set), given) << g;
    EXPECT_EQ(gradientOf(g, wrong), own) << g;
  }
}

TEST(PhConvertToShapesCommand, ALottieGetsATimelineAndIsTakenBack) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Lottie");
  layer->setSize({100.0f, 100.0f});
  const auto file =
      std::filesystem::temp_directory_path() / "PhLottieLayersTest.json";
  std::ofstream(file) << fileOf(
      layerOf("Ball",
              R"("p":{"a":1,"k":[{"t":0,"s":[20,50]},{"t":20,"s":[80,50]}]})",
              kBox + R"(,{"ty":"fl","c":{"sid":"paint"},"o":{"k":100}})"),
      R"("slots":{"paint":{"p":{"k":[1,0,0]}}},)"
      R"("markers":[{"tm":10,"cm":"then","dr":5}],)");
  auto animation = std::make_shared<PhLottieResource>();
  animation->loadSource(file.string());
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  layer->addComponent(lottie);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  EXPECT_TRUE(PhConvertToShapesCommand::isFor(*layer));
  EXPECT_FALSE(PhConvertToShapesCommand(layer).whyNot().empty()) << "none yet";
  animation->load();
  std::filesystem::remove(file);
  lottie->setAnimation(PhRef<PhLottieResource>(animation));
  lottie->setLoop(false);
  lottie->setPlaybackRate(2.0f);

  PhConvertToShapesCommand convert(layer);
  ASSERT_EQ(convert.whyNot(), "");
  const auto before = layer->nodeComponents();
  for (int i = 0; i < 2; ++i) {
    convert.execute();
    EXPECT_FALSE(layer->getComponent<PhLottieLayerComponent>());
    auto *timeline = layer->getComponent<PhTimelineLayerComponent>();
    ASSERT_TRUE(timeline);
    EXPECT_FALSE(timeline->loop());
    EXPECT_DOUBLE_EQ(timeline->speed(), 2.0);
    const PhTimeline line = timeline->timeline();
    const auto &tracks = line.tracks();
    const auto markers =
        std::ranges::find(tracks, Track::Marker, &PhTimelineTrack::kind);
    ASSERT_NE(markers, tracks.end());
    EXPECT_EQ(markers->clips[0].reference, "then");
    EXPECT_NEAR(markers->clips[0].start, 1.0, 1e-9);
    ASSERT_EQ(layer->childCount(), 1u);
    PhLayer *ball = layer->getChild(0);
    EXPECT_EQ(ball->getComponent<PhShapeLayerComponent>()->fillColor(),
              PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    timeline->setTime(1.0);
    timeline->evaluateNow();
    EXPECT_NEAR(ball->position().x(), 0.0f, 1e-3f);
    convert.undo();
    EXPECT_EQ(layer->childCount(), 0u);
    EXPECT_EQ(layer->nodeComponents(), before);
  }
}
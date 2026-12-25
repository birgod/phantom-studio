#include <animation/PhTimeline.hpp>
#include <command/node/PhConvertToShapesCommand.hpp>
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
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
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

} // namespace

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
      R"({"ty":5,"nm":"T","ip":0,"op":20,"ks":{}},)" +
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
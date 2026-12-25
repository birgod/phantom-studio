#include "animation/PhLottieFile.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "command/node/PhConvertToShapesCommand.hpp"
#include "core/PhBase64.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <miniz.h>

namespace {

namespace fs = std::filesystem;
using Entries = std::vector<std::pair<std::string, std::string>>;

std::string zipOf(const Entries &files) {
  mz_zip_archive zip{};
  mz_zip_writer_init_heap(&zip, 0, 0);
  for (const auto &[name, bytes] : files)
    mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(),
                          MZ_BEST_COMPRESSION);
  void *made = nullptr;
  size_t size = 0;
  mz_zip_writer_finalize_heap_archive(&zip, &made, &size);
  std::string out(static_cast<const char *>(made), size);
  mz_free(made);
  mz_zip_writer_end(&zip);
  return out;
}

// A red box as wide as the animation, for `frames` of 30 a second. The layer is
// named by how wide it is.
std::string animation(int width, int frames, const std::string &more = "") {
  const std::string end = std::to_string(frames), w = std::to_string(width);
  return R"({"v":"5.7.0","fr":30,"ip":0,"op":)" + end + R"(,"w":)" + w +
         R"(,"h":100,)" + more + R"("layers":[{"ty":4,"nm":")" + w +
         R"(","ip":0,"op":)" + end +
         R"(,"st":0,"sr":1,"ks":{},"shapes":[{"ty":"gr","it":[{"ty":"rc",)"
         R"("p":{"a":0,"k":[)" +
         std::to_string(width / 2) + R"(,50]},"s":{"a":0,"k":[)" + w +
         R"(,50]},"r":{"a":0,"k":0}},{"ty":"fl","c":{"a":0,"k":[1,0,0]},)"
         R"("o":{"a":0,"k":100}},{"ty":"tr"}]}]}]})";
}

const std::string kTwo =
    R"({"version":"2","initial":{"animation":"b"},"animations":[{"id":"a"},)"
    R"({"id":"b"}]})";

std::string two() {
  return zipOf({{"manifest.json", kTwo},
                {"a/a.json", animation(100, 30,
                                       R"("markers":[{"tm":15,)"
                                       R"("cm":"end","dr":15}],)")},
                {"a/b.json", animation(200, 60)}});
}

class PhLottieFileTest : public ::testing::Test {
protected:
  void SetUp() override {
    path = fs::temp_directory_path() /
           (std::string("PhLottieFileTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name() +
            ".lottie");
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove(path, ignored);
  }
  std::shared_ptr<PhLottieResource> resourceOf(const std::string &bytes) {
    std::ofstream(path, std::ios::binary) << bytes;
    auto resource = std::make_shared<PhLottieResource>();
    resource->loadSource(path.string());
    resource->load();
    return resource;
  }

  fs::path path;
};

} // namespace

TEST_F(PhLottieFileTest, AJsonIsOneAnimation) {
  const std::string json = animation(100, 30);
  const PhLottieFile file = PhLottieFile::read(json, "project://in/a.json");
  ASSERT_EQ(file.animations.size(), 1u);
  EXPECT_EQ(file.animations[0].name, "");
  EXPECT_EQ(file.animations[0].json, json);
  EXPECT_EQ(file.folder, "project://in");
  EXPECT_FALSE(file.packed);
  EXPECT_TRUE(PhLottieFile::isOne(json));
}

TEST_F(PhLottieFileTest, BothVersionsOfAnArchiveAreRead) {
  const std::string a = animation(100, 30), b = animation(200, 60);
  const std::string list = R"("animations":[{"id":"a"},{"id":"b b"}]})";
  const struct {
    std::string manifest, folder, pictures;
    size_t first;
  } cases[] = {
      {R"({"version":"1",)" + list, "animations/", "images/", 0},
      {R"({"version":"1.0","activeAnimationId":"b b",)" + list, "animations/",
       "images/", 1},
      {R"({"version":"2",)" + list, "a/", "i/", 0},
      {R"({"version":"2","initial":{"animation":"b b"},)" + list, "a/", "i/",
       1},
      {R"({"version":"2","initial":{"animation":"none"},)" + list, "a/", "i/",
       0},
  };
  for (const auto &each : cases) {
    const std::string bytes = zipOf({{each.pictures + "p.png", "a picture"},
                                     {each.folder + "a.json", a},
                                     {each.folder + "b b.json", b},
                                     {each.folder + "unlisted.json", a},
                                     {"readme.txt", "nothing of it"},
                                     {"manifest.json", each.manifest}});
    EXPECT_TRUE(PhLottieFile::isOne(bytes)) << each.manifest;
    const PhLottieFile file = PhLottieFile::read(bytes, "in/a.lottie");
    ASSERT_EQ(file.animations.size(), 2u) << each.manifest;
    EXPECT_EQ(file.animations[0].name, "a");
    EXPECT_EQ(file.animations[0].json, a);
    EXPECT_EQ(file.animations[1].name, "b b");
    EXPECT_EQ(file.animations[1].json, b);
    EXPECT_EQ(file.first, each.first) << each.manifest;
    EXPECT_EQ(file.folder, "") << "nothing beside it is a part of it";
    ASSERT_TRUE(file.packed);
    ASSERT_EQ(file.packed->size(), 1u);
    EXPECT_EQ(file.packed->begin()->first, each.pictures + "p.png");
  }
}

TEST_F(PhLottieFileTest, WhatIsNoneIsRefused) {
  const std::string a = animation(100, 30);
  for (const std::string &bytes :
       {zipOf({{"a/a.json", a}}), zipOf({{"manifest.json", "no json"}}),
        zipOf({{"manifest.json", R"({"animations":3})"}}),
        zipOf({{"manifest.json", R"([1])"}, {"a/a.json", a}})}) {
    EXPECT_FALSE(PhLottieFile::isOne(bytes));
    EXPECT_TRUE(PhLottieFile::read(bytes, "a.lottie").animations.empty());
  }
  // Entries that are none, that are not there, and one that is there twice.
  const PhLottieFile file = PhLottieFile::read(
      zipOf({{"manifest.json",
              R"({"animations":[1,{},{"id":""},{"id":"../a"},{"id":"c"},)"
              R"({"id":7},{"id":"a"},{"id":"a"}]})"},
             {"a/a.json", a},
             {"a/.json", a}}),
      "a.lottie");
  ASSERT_EQ(file.animations.size(), 1u);
  EXPECT_EQ(file.animations[0].name, "a");
  // Far more than it takes up.
  EXPECT_TRUE(
      PhLottieFile::read(zipOf({{"manifest.json", kTwo},
                                {"a/a.json", a},
                                {"i/p.png", std::string(129 << 20, 'x')}}),
                         "a.lottie")
          .animations.empty());
}

// By the whole path, with a stroke before it, or by its name alone.
TEST_F(PhLottieFileTest, APictureIsFoundHoweverItIsNamed) {
  const PhLottie::Packed packed{{"i/a.png", "a"}, {"i/b.webp", "b"}};
  for (const char *name : {"i/a.png", "/i/a.png", "a.png", "images/a.png"}) {
    const std::string *found = PhLottie::find(packed, name);
    ASSERT_TRUE(found) << name;
    EXPECT_EQ(*found, "a") << name;
  }
  for (const char *name : {"", "/", "i/", "c.png", ".png", "../c.png"})
    EXPECT_FALSE(PhLottie::find(packed, name)) << name;
}

TEST_F(PhLottieFileTest, ItsFontsComeWithEachAnimation) {
  const std::string fonts =
      R"("fonts":{"list":[{"fName":"A","fFamily":"A","fStyle":"Regular",)"
      R"("fPath":"/f/a.ttf"},{"fName":"B","fFamily":"B","fStyle":"Bold",)"
      R"("fPath":"b.otf","origin":0},{"fName":"C","fFamily":"C",)"
      R"("fStyle":"Bold","fPath":"f/c.ttf"},{"fName":"D"}]},)";
  const PhLottieFile file = PhLottieFile::read(
      zipOf({{"manifest.json", R"({"animations":[{"id":"a"}]})"},
             {"a/a.json", animation(100, 30, fonts)},
             {"f/a.ttf", "letters"},
             {"f/b.otf", "OTTO letters"}}),
      "a.lottie");
  ASSERT_EQ(file.animations.size(), 1u);
  const std::string &json = file.animations[0].json;
  EXPECT_NE(json.find("data:font/ttf;base64," + phBase64Encode("letters")),
            std::string::npos)
      << json;
  EXPECT_NE(json.find("data:font/otf;base64," + phBase64Encode("OTTO letters")),
            std::string::npos)
      << json;
  EXPECT_NE(json.find("f/c.ttf"), std::string::npos) << "not there";
  PhLottie lottie;
  EXPECT_TRUE(lottie.load(json));

  // A large one that is named over and over does not fill the memory.
  std::string often = R"("fonts":{"list":[{"fPath":"a.ttf"})";
  for (int i = 0; i < 100; ++i)
    often += R"(,{"fPath":"a.ttf"})";
  const PhLottieFile large = PhLottieFile::read(
      zipOf({{"manifest.json", R"({"animations":[{"id":"a"},{"id":"b"}]})"},
             {"a/a.json", animation(100, 30, often + "]},")},
             {"a/b.json", animation(100, 30, often + "]},")},
             {"f/a.ttf", std::string(30 << 20, '\0')}}),
      "a.lottie");
  ASSERT_EQ(large.animations.size(), 2u);
  EXPECT_LT(large.animations[0].json.size() + large.animations[1].json.size(),
            size_t{45} << 20);
}

TEST_F(PhLottieFileTest, AnAssetHasAllOfThem) {
  const auto resource = resourceOf(two());
  EXPECT_EQ(PhAssetTypes::typeForFile(path.string()), "LottieResource");
  EXPECT_EQ(resource->status().severity, PhSeverity::Ok)
      << resource->status().message;
  EXPECT_NE(resource->status().message.find("2 animations"), std::string::npos)
      << resource->status().message;
  EXPECT_EQ(resource->animations(), (std::vector<std::string>{"a", "b"}));
  EXPECT_FLOAT_EQ(resource->size().x(), 200.0f) << "the first to be shown";
  EXPECT_DOUBLE_EQ(resource->duration(), 2.0);
  ASSERT_TRUE(resource->file("a"));
  EXPECT_FLOAT_EQ(resource->file("a")->size().x(), 100.0f);
  EXPECT_EQ(resource->file("none"), resource->file());
  PhLottie lottie;
  ASSERT_TRUE(lottie.open(path.string()));
  EXPECT_FLOAT_EQ(lottie.width(), 200.0f);

  // One of them alone is nothing to choose from.
  const auto one =
      resourceOf(zipOf({{"manifest.json", R"({"animations":[{"id":"a"}]})"},
                        {"a/a.json", animation(100, 30)}}));
  EXPECT_TRUE(one->animations().empty());
  EXPECT_EQ(one->status().severity, PhSeverity::Ok);
}

TEST_F(PhLottieFileTest, AnAssetSaysWhatIsNotShown) {
  const auto messageOf = [&](const Entries &entries, PhSeverity severity) {
    const auto resource = resourceOf(zipOf(entries));
    EXPECT_EQ(resource->status().severity, severity);
    return resource->status().message;
  };
  const std::string a = animation(100, 30);
  EXPECT_NE(messageOf({{"manifest.json",
                        R"({"animations":[{"id":"a","initialTheme":"dark"}]})"},
                       {"a/a.json", a}},
                      PhSeverity::Warning)
                .find("dark"),
            std::string::npos);
  // The one that is to be shown first is broken: the other is.
  EXPECT_NE(messageOf({{"manifest.json", kTwo},
                       {"a/a.json", a},
                       {"a/b.json", R"({"layers":3})"}},
                      PhSeverity::Warning)
                .find("b in it"),
            std::string::npos);
  const std::string picture =
      R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":320,"h":200,"assets":[)"
      R"({"id":"p","w":16,"h":16,"u":"/i/","p":"p.png","e":0}],"layers":[)"
      R"({"ty":2,"refId":"p","nm":"a","ip":0,"op":60,"st":0,"sr":1,"ks":{}}]})";
  EXPECT_NE(messageOf({{"manifest.json", R"({"animations":[{"id":"a"}]})"},
                       {"a/a.json", picture}},
                      PhSeverity::Warning)
                .find("p.png"),
            std::string::npos);
  messageOf({{"manifest.json", kTwo}, {"a/a.json", R"({"layers":3})"}},
            PhSeverity::Error);
}

TEST_F(PhLottieFileTest, ALayerPlaysTheOneThatIsChosen) {
  PhLottieLayerComponent lottie;
  EXPECT_FALSE(lottie.hasClips());
  lottie.setAnimation(PhRef<PhLottieResource>(resourceOf(two())));
  EXPECT_TRUE(lottie.hasClips());
  EXPECT_EQ(lottie.clipOptions(), "\tFirst\na\nb");
  EXPECT_DOUBLE_EQ(lottie.duration(), 2.0);
  EXPECT_EQ(lottie.markerOptions(), "\tAll");
  lottie.setClip("a");
  EXPECT_DOUBLE_EQ(lottie.duration(), 1.0);
  EXPECT_FLOAT_EQ(lottie.preferredLayerSize().x(), 100.0f);
  EXPECT_EQ(lottie.markerOptions(), "\tAll\nend");
  lottie.setClip("none");
  EXPECT_DOUBLE_EQ(lottie.duration(), 2.0);
}

TEST_F(PhLottieFileTest, TheOneThatIsChosenBecomesShapes) {
  PhSceneComposite scene;
  PhLayer *layer = scene.rootLayer()->createChild("Lottie");
  layer->setSize({100.0f, 100.0f});
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  layer->addComponent(lottie);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  lottie->setAnimation(PhRef<PhLottieResource>(resourceOf(two())));
  for (const auto &[clip, name] :
       {std::pair{"a", "100"}, std::pair{"b", "200"}, std::pair{"", "200"}}) {
    lottie->setClip(clip);
    PhConvertToShapesCommand convert(layer);
    ASSERT_EQ(convert.whyNot(), "");
    convert.execute();
    // One that is wider than the layer lies in another that makes it fit.
    const PhLayer *box = layer;
    while (box->childCount() == 1)
      box = box->getChild(0);
    EXPECT_EQ(box->name(), name) << clip;
    convert.undo();
  }
}

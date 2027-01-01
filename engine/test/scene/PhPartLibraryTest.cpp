// Parts of one project, used in another.

#include "scene/prefab/PhPartLibrary.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhPrefabLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

std::string contentOf(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

void put(const fs::path &path, const std::string &content) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << content;
}

class PhPartLibraryTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhPartLibraryTest_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top);
    userBefore = PhFilePath::userRoot();
    PhFilePath::setUserRoot(top / "user");
    openProject("One");
    library = PhEngine::instance().findSubsystem<PhPartLibrary>();
    ASSERT_NE(library, nullptr);
  }
  void TearDown() override {
    PhEngine::instance().closeProject();
    PhFilePath::setUserRoot(userBefore);
    fs::remove_all(top);
  }

  void openProject(const std::string &name) {
    PhEngine::instance().closeProject();
    root = top / name;
    if (!fs::exists(root)) {
      fs::create_directories(root / "assets");
      ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), name));
    }
    ASSERT_NE(PhEngine::instance().openProject(PhFilePath::toUtf8(root)),
              nullptr);
  }
  PhAssetServer &assets() {
    return PhEngine::instance().getSubsystem<PhAssetServer>();
  }
  // An asset of a picture in `folder`, with its data; its id.
  std::string addPicture(const std::string &folder, const std::string &name,
                         const std::string &content) {
    put(root / "assets" / folder / name, content);
    PhAsset asset;
    asset.id = PhAsset::generateId();
    asset.typeName = "ImageTextureResource";
    asset.source = "assets://" + folder + "/" + name;
    const std::string path =
        PhFilePath::toUtf8(root / "assets" / folder / (name + ".asset"));
    EXPECT_TRUE(asset.save(path));
    EXPECT_TRUE(assets().loadAsset(path));
    return asset.id;
  }
  // A prefab of a text that says `text`, whatever that is.
  std::string addCard(const std::string &name, const std::string &text) {
    PhLayer card("Card");
    auto component = std::make_shared<PhTextLayerComponent>();
    component->setText(text);
    card.addComponent(component);
    const fs::path path = root / "assets" / (name + ".prefab");
    EXPECT_TRUE(PhSceneNodeArchive::savePrefab(card, PhFilePath::toUtf8(path)));
    return "assets://" + name + ".prefab";
  }
  std::string save(const std::string &prefab, const std::string &name) {
    std::string error;
    const std::string folder = library->save(prefab, name, "", {}, error);
    EXPECT_EQ(error, "");
    return folder;
  }
  PhPart own(const std::string &name) {
    for (const PhPart &part : library->parts())
      if (part.isOwn && part.name == name)
        return part;
    ADD_FAILURE() << "no part " << name;
    return {};
  }
  std::string bring(const std::string &name) {
    std::string error;
    const std::string path = library->bring(own(name).prefab, error);
    EXPECT_EQ(error, "");
    return path;
  }
  std::string readBack(const std::string &path) {
    return contentOf(PhFilePath::resolve(path));
  }

  fs::path top;
  fs::path root;
  fs::path userBefore;
  PhPartLibrary *library = nullptr;
};

TEST_F(PhPartLibraryTest, APartIsInTheNextProjectWithWhatItUses) {
  const std::string picture = addPicture("Pictures", "Logo.png", "a logo");
  const std::string card = addCard("Card", picture);
  std::string error;
  ASSERT_NE(library->save(card, "Name Card", "Says who it is",
                          {"title", "lower"}, error),
            "")
      << error;

  openProject("Two");
  const PhPart part = own("Name Card");
  EXPECT_EQ(part.description, "Says who it is");
  EXPECT_EQ(part.tags, (std::vector<std::string>{"title", "lower"}));
  EXPECT_FALSE(part.is3d);
  EXPECT_TRUE(library->holds(part.prefab));
  const std::string brought = bring("Name Card");
  EXPECT_EQ(brought, "assets://Parts/Name Card/Card.prefab");
  EXPECT_FALSE(library->holds(brought));

  const PhAsset *asset = assets().findById(picture);
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->source, "assets://Parts/Name Card/Pictures/Logo.png");
  EXPECT_EQ(readBack(asset->source), "a logo");
  EXPECT_NE(readBack(brought).find(picture), std::string::npos);
}

TEST_F(PhPartLibraryTest, APrefabInAPrefabComesAlongAndIsNamedWhereItIsNow) {
  addCard("Inner", "Hello");
  PhLayer outer("Outer");
  PhLayer *use = outer.createChild("Use");
  ASSERT_TRUE(PhPrefabUse::place(*use, "assets://Inner.prefab"));
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(
      outer, PhFilePath::toUtf8(root / "assets/Outer.prefab")));
  save("assets://Outer.prefab", "Both");

  openProject("Two");
  const std::string brought = bring("Both");
  EXPECT_NE(readBack(brought).find("assets://Parts/Both/Inner.prefab"),
            std::string::npos);
  PhLayer place("Place");
  ASSERT_TRUE(PhPrefabUse::place(place, brought));
  PhSceneNode *made =
      PhPrefabUse::of(*place.getComponent<PhPrefabLayerComponent>())->content();
  ASSERT_NE(made, nullptr);
  auto *layer = static_cast<PhLayer *>(made)->findChild("Inner");
  ASSERT_NE(layer, nullptr);
  EXPECT_TRUE(fs::exists(root / "assets/Parts/Both/Inner.prefab"));
}

TEST_F(PhPartLibraryTest, UsedAgainItIsTheOneThatIsThereAsItWasChanged) {
  save(addCard("Card", "First"), "Card");
  openProject("Two");
  const std::string brought = bring("Card");
  std::string text = readBack(brought);
  text.replace(text.find("First"), 5, "Mine!");
  put(PhFilePath::resolve(brought), text);
  EXPECT_EQ(bring("Card"), brought);
  EXPECT_NE(readBack(brought).find("Mine!"), std::string::npos);
}

TEST_F(PhPartLibraryTest, AnotherPartOfTheSameNameGoesBesideTheFirst) {
  save(addCard("Card", "First"), "Card");
  openProject("Two");
  const std::string first = bring("Card");
  openProject("One");
  fs::remove(root / "assets/Card.prefab");
  save(addCard("Card", "Second"), "Card");
  openProject("Two");
  const std::string second = bring("Card");
  EXPECT_EQ(second, "assets://Parts/Card 2/Card.prefab");
  EXPECT_NE(readBack(first).find("First"), std::string::npos);
  EXPECT_NE(readBack(second).find("Second"), std::string::npos);
  EXPECT_EQ(bring("Card"), second);
}

TEST_F(PhPartLibraryTest, NothingIsCopiedIntoTheProjectItIsFrom) {
  const std::string card =
      addCard("Card", addPicture("Pictures", "Logo.png", "a logo"));
  save(card, "Card");
  EXPECT_EQ(bring("Card"), card);
  EXPECT_FALSE(fs::exists(root / "assets/Parts"));
}

TEST_F(PhPartLibraryTest, AnAssetTheProjectHasElsewhereIsUsedThere) {
  const std::string picture = addPicture("Pictures", "Logo.png", "a logo");
  save(addCard("Card", picture), "Card");
  openProject("Two");
  addPicture("Mine", "Logo.png", "a logo");
  // The same asset, in another folder than it was.
  PhAsset asset;
  asset.id = picture;
  asset.typeName = "ImageTextureResource";
  asset.source = "assets://Mine/Logo.png";
  const std::string path = PhFilePath::toUtf8(root / "assets/Mine/Same.asset");
  ASSERT_TRUE(asset.save(path));
  ASSERT_TRUE(assets().loadAsset(path));
  EXPECT_EQ(bring("Card"), "assets://Parts/Card/Card.prefab");
  EXPECT_FALSE(fs::exists(root / "assets/Parts/Card/Pictures"));
  EXPECT_EQ(assets().findById(picture)->source, "assets://Mine/Logo.png");
}

TEST_F(PhPartLibraryTest, AModelBringsTheFilesItNames) {
  put(root / "assets/Models/Skins/Old Oak.png", "bark");
  put(root / "assets/Models/Other.png", "not of it");
  const std::string model = addPicture(
      "Models", "Tree.gltf", R"({"images":[{"uri":"Skins/Old%20Oak.png"}]})");
  save(addCard("Card", model), "Tree");
  openProject("Two");
  bring("Tree");
  EXPECT_EQ(contentOf(root / "assets/Parts/Tree/Models/Skins/Old Oak.png"),
            "bark");
  EXPECT_FALSE(fs::exists(root / "assets/Parts/Tree/Models/Other.png"));
}

TEST_F(PhPartLibraryTest, AFileOutsideTheProjectIsTheNextOnesOwn) {
  put(top / "elsewhere/Film.mp4", "a film");
  PhAsset asset;
  asset.id = PhAsset::generateId();
  asset.typeName = "ImageTextureResource";
  asset.mode = PhAssetMode::Reference;
  asset.source = PhFilePath::toUtf8(top / "elsewhere/Film.mp4");
  const std::string path = PhFilePath::toUtf8(root / "assets/Film.asset");
  ASSERT_TRUE(asset.save(path));
  ASSERT_TRUE(assets().loadAsset(path));
  save(addCard("Card", asset.id), "Film");
  openProject("Two");
  bring("Film");
  const PhAsset *known = assets().findById(asset.id);
  ASSERT_NE(known, nullptr);
  EXPECT_EQ(known->mode, PhAssetMode::Copy);
  EXPECT_EQ(readBack(known->source), "a film");
  EXPECT_TRUE(known->source.starts_with("assets://Parts/Film/"));
}

TEST_F(PhPartLibraryTest, WordsFindAPartByItsNameItsTextAndItsTags) {
  PhPart part;
  part.name = "Name Title";
  part.description = "Slides in from the left";
  part.tags = {"lower third"};
  EXPECT_TRUE(PhPartLibrary::fits(part, ""));
  EXPECT_TRUE(PhPartLibrary::fits(part, "TITLE left"));
  EXPECT_TRUE(PhPartLibrary::fits(part, " third  name "));
  EXPECT_FALSE(PhPartLibrary::fits(part, "title right"));
}

TEST_F(PhPartLibraryTest, APartOfNodesInSpaceSaysSo) {
  PhNode3d node("Lamp");
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(
      node, PhFilePath::toUtf8(root / "assets/Lamp.prefab")));
  save("assets://Lamp.prefab", "Lamp");
  EXPECT_TRUE(own("Lamp").is3d);
}

TEST_F(PhPartLibraryTest, WhatCannotBeSaidSaysWhy) {
  std::string error;
  EXPECT_EQ(library->save("assets://None.prefab", "Card", "", {}, error), "");
  EXPECT_NE(error, "");
  EXPECT_EQ(library->save(addCard("Card", "A"), " ", "", {}, error), "");
  EXPECT_NE(error, "");
  EXPECT_EQ(library->bring("assets://Card.prefab", error), "");
  EXPECT_NE(error, "");
}

TEST_F(PhPartLibraryTest, APartThatLeadsOutOfItsFolderIsRefused) {
  const fs::path folder = save(addCard("Card", "A"), "Card");
  openProject("Two");
  std::string about = contentOf(folder / "part.toml");
  const std::string part = own("Card").prefab;
  const size_t at = about.find("file = ");
  ASSERT_NE(at, std::string::npos) << about;
  about.replace(at, about.find('\n', at) - at, "file = \"../../../../x\"");
  put(folder / "part.toml", about);
  std::string error;
  EXPECT_EQ(library->bring(part, error), "");
  EXPECT_NE(error, "");
}

TEST_F(PhPartLibraryTest, OnlyOnesOwnPartsAreRemoved) {
  const std::string folder = save(addCard("Card", "A"), "Card");
  EXPECT_TRUE(library->hasOwn("Card"));
  EXPECT_FALSE(library->remove(PhFilePath::toUtf8(root)));
  EXPECT_FALSE(library->remove("user://parts"));
  EXPECT_FALSE(library->remove(folder + "/files"));
  EXPECT_TRUE(fs::exists(root));
  EXPECT_TRUE(fs::exists(fs::path(folder) / "part.toml"));
}

TEST_F(PhPartLibraryTest, EveryPartThatComesAlongWorksInAProject) {
  int count = 0;
  for (const PhPart &part : library->parts()) {
    SCOPED_TRACE(part.name);
    ASSERT_FALSE(part.isOwn);
    ++count;
    EXPECT_NE(part.description, "");
    EXPECT_NE(part.picture, "");
    EXPECT_FALSE(library->remove(part.id));
    std::string error;
    const std::string path = library->bring(part.prefab, error);
    ASSERT_EQ(error, "");
    PhLayer layer("Place");
    ASSERT_TRUE(PhPrefabUse::place(layer, path));
    const PhPrefabUse &use =
        *PhPrefabUse::of(*layer.getComponent<PhPrefabLayerComponent>());
    ASSERT_NE(use.content(), nullptr);
    EXPECT_FALSE(use.controlNames().empty());
    // Nothing in it is left of the project it was made in.
    for (const auto &entry : fs::recursive_directory_iterator(
             root / "assets/Parts" / fs::path(part.id).filename()))
      if (entry.path().extension() != ".png" && entry.is_regular_file()) {
        const std::string text = contentOf(entry.path());
        for (size_t at = 0;
             (at = text.find("assets://", at)) != std::string::npos; ++at)
          EXPECT_EQ(text.compare(at, 15, "assets://Parts/"), 0)
              << entry.path() << ": " << text.substr(at, 60);
      }
  }
  EXPECT_GE(count, 25);
}

// A title of the library is placed, and only its words are typed.
TEST_F(PhPartLibraryTest, ATitleFitsItsWordsAndComesAndGoesAsTheScenePlays) {
  std::string error;
  std::string path;
  for (const PhPart &part : library->parts())
    if (part.name == "Name Bars")
      path = library->bring(part.prefab, error);
  ASSERT_NE(path, "") << error;
  PhSceneComposite scene;
  scene.load();
  PhLayer *layer = scene.rootLayer()->createChild("Who");
  ASSERT_TRUE(PhPrefabUse::place(*layer, path));
  auto *use = layer->getComponent<PhPrefabLayerComponent>();
  const auto wide = [&] {
    const auto *plate = static_cast<PhLayer *>(use->prefabUse().content())
                            ->findChild("Name Plate");
    return plate ? plate->size().x() : -1.0f;
  };
  using Members = std::map<std::string, PhVariant>;
  const auto give = [&](Members values) {
    use->setValues(PhVariant(std::make_shared<Members>(std::move(values))));
    scene.advanceContent(0.0);
  };
  // Standing still it is all there, as long as its words are.
  give({{"name", PhVariant(std::string("Al"))}});
  const float little = wide();
  EXPECT_GT(little, 56.0f);
  give({{"name", PhVariant(std::string("Alexandra Morgan-Smith"))}});
  const float much = wide();
  EXPECT_FALSE(scene.advanceContent(0.0)) << "it is drawn for ever";
  EXPECT_GT(much, little * 2.0f);
  give({{"name", PhVariant(std::string("Al"))}, {"shown", PhVariant(0.0)}});
  EXPECT_EQ(wide(), 0.0f);

  give({{"name", PhVariant(std::string("Al"))},
        {"delay", PhVariant(1.0)},
        {"stay", PhVariant(2.0)}});
  EXPECT_NEAR(wide(), little, 1.0f);
  scene.start();
  double time = 0.0;
  const auto playTo = [&](double until) {
    for (; time < until - 0.01; time += 0.05) {
      scene.update(0.05);
      scene.advanceContent(time);
    }
    return wide();
  };
  EXPECT_EQ(playTo(0.9), 0.0f);
  const float coming = playTo(1.3);
  EXPECT_GT(coming, 0.0f);
  EXPECT_LT(coming, little - 1.0f);
  EXPECT_NEAR(playTo(4.0), little, 1.0f);
  EXPECT_NEAR(playTo(5.2), 0.0f, 1e-3f);
  scene.stop();
  PhPrefabUse::refreshAll(scene);
  scene.advanceContent(0.0);
  EXPECT_NEAR(wide(), little, 1.0f);
}

} // namespace

#include "resource/ai/PhKnowledgeBaseResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhAiTypes.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
#include "resource/PhResourceServer.hpp"
#include "PhTestDirectories.hpp"
#include "PhTestProviders.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

class MockEmbedProvider : public PhAiProvider {
public:
  std::string name() const override { return "mockembed"; }
  bool supportsEmbedding() const override { return true; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
  static inline std::atomic<int> calls = 0;
  std::vector<float> embed(const std::string &text) override {
    ++calls;
    static const char *kw[] = {"cat", "dog", "car"};
    std::vector<float> v(3, 0.0f);
    for (size_t i = 0; i < 3; ++i)
      if (text.find(kw[i]) != std::string::npos)
        v[i] = 1.0f;
    return v;
  }
};

PhAiServer *freshAiServerWithEmbedder(bool withProvider) {
  auto &engine = PhEngine::getInstance();
  if (!engine.findSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.findSubsystem<PhAiServer>();
  if (withProvider)
    PhTestProviders::server().add(std::make_shared<MockEmbedProvider>());
  return server;
}

} // namespace

TEST(PhKnowledgeBaseResource, BuildSaveLoadRetrieve) {
  freshAiServerWithEmbedder(true);
  const std::string path = PhFilePath::toUtf8(phTestFile("kb.phkb"));

  {
    PhKnowledgeBaseResource kb;
    EXPECT_TRUE(kb.addDocument("c", "the cat sat"));
    EXPECT_TRUE(kb.addDocument("d", "the dog ran"));
    EXPECT_TRUE(kb.addDocument("v", "the car drove"));
    EXPECT_EQ(kb.documentCount(), 3u);
    ASSERT_TRUE(kb.saveAs(path));
  }

  {
    // A fresh resource restores the persisted index without re-embedding docs.
    PhKnowledgeBaseResource kb;
    ASSERT_TRUE(kb.loadSource(path));
    kb.load(); // runs onLoad -> deserialize index
    EXPECT_EQ(kb.documentCount(), 3u);

    auto hits = kb.retrieve("where is the cat", 1);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0].id, "c");
    EXPECT_EQ(hits[0].text, "the cat sat");
  }

  std::remove(path.c_str());
  PhEngine::getInstance().finalize();
}

TEST(PhKnowledgeBaseResource, InertWithoutEmbeddingProvider) {
  freshAiServerWithEmbedder(false); // server present, no embedding provider

  PhKnowledgeBaseResource kb;
  EXPECT_FALSE(kb.addDocument("c", "the cat sat"));
  EXPECT_EQ(kb.documentCount(), 0u);
  EXPECT_TRUE(kb.retrieve("cat", 3).empty());

  PhEngine::getInstance().finalize();
}

namespace {

void write(const std::filesystem::path &path, const std::string &text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

bool updated(const PhKnowledgeBaseResource &kb) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (kb.isUpdating()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

bool hasPieceOf(PhKnowledgeBaseResource &kb, const std::string &query,
                const std::string &file) {
  const auto hits = kb.retrieve(query, 1);
  return !hits.empty() && hits[0].id.find(file) != std::string::npos;
}

} // namespace

// Its sources read as it loads; then only what changed, and what went from a
// folder taken out.
TEST(PhKnowledgeBaseResource, KeepsUpWithItsSources) {
  freshAiServerWithEmbedder(true);
  const auto docs = phTestFile("kb-sources");
  std::filesystem::remove_all(docs);
  write(docs / "cats.md", "# Cats\n\nthe cat sat on the mat");
  write(docs / "dogs.txt", "the dog ran");
  write(docs / "more" / "cars.html",
        "<html><head><title>Cars</title><style>p{}</style></head>"
        "<body><p>the car drove</p></body></html>");
  write(docs / ".hidden.txt", "the cat hid");
  write(docs / "picture.bin", "cat");

  PhKnowledgeBaseResource kb;
  kb.setSources({PhFilePath::toUtf8(docs)});
  kb.load();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(kb.documentCount(), 3u) << kb.getStatus().message;
  EXPECT_EQ(kb.getStatus().message, "3 pieces from 3 files");
  EXPECT_TRUE(hasPieceOf(kb, "car", "cars.html"));
  const auto car = kb.retrieve("car", 1);
  ASSERT_FALSE(car.empty());
  EXPECT_EQ(car[0].text, "the car drove");

  // Nothing changed: nothing embedded.
  const int before = MockEmbedProvider::calls;
  kb.update();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(MockEmbedProvider::calls, before);

  write(docs / "dogs.txt", "the dog sat with the cat");
  std::filesystem::remove(docs / "cats.md");
  kb.update();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(kb.documentCount(), 2u);
  EXPECT_EQ(MockEmbedProvider::calls, before + 1);
  EXPECT_TRUE(hasPieceOf(kb, "cat", "dogs.txt"));

  // Everything again.
  const int beforeRebuild = MockEmbedProvider::calls;
  kb.rebuild();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(kb.documentCount(), 2u);
  EXPECT_EQ(MockEmbedProvider::calls, beforeRebuild + 2);

  kb.unload();
  std::filesystem::remove_all(docs);
  PhEngine::getInstance().finalize();
}

// A runtime shipped without the documents still answers from them.
TEST(PhKnowledgeBaseResource, AMissingSourceKeepsWhatItGave) {
  freshAiServerWithEmbedder(true);
  const auto docs = phTestFile("kb-missing");
  std::filesystem::remove_all(docs);
  write(docs / "dogs.txt", "the dog ran");

  PhKnowledgeBaseResource kb;
  kb.setSources({PhFilePath::toUtf8(docs / "dogs.txt")});
  kb.load();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(kb.documentCount(), 1u);

  std::filesystem::remove_all(docs);
  kb.update();
  ASSERT_TRUE(updated(kb));
  EXPECT_EQ(kb.documentCount(), 1u);
  EXPECT_NE(kb.getStatus().message.find("not there"), std::string::npos)
      << kb.getStatus().message;
  kb.unload();
  PhEngine::getInstance().finalize();
}

// What a workflow adds is cut as the sources are, and replaces what the
// source had.
TEST(PhKnowledgeBaseResource, AddTextCutsAndReplaces) {
  freshAiServerWithEmbedder(true);
  PhKnowledgeBaseResource kb;
  kb.setChunkSize(30);
  kb.setChunkOverlap(0);
  kb.load();
  std::string error;
  const int pieces = kb.addText(
      "mail:1",
      "The cat sat on the mat. The dog ran in the park. The car drove off.",
      error);
  EXPECT_EQ(pieces, 3) << error;
  EXPECT_EQ(kb.documentCount(), 3u);
  EXPECT_EQ(kb.addText("mail:1", "Only the dog now.", error), 1);
  EXPECT_EQ(kb.documentCount(), 1u);
  EXPECT_TRUE(hasPieceOf(kb, "dog", "mail:1#"));
  EXPECT_EQ(kb.addText("", "no source", error), 0);
  EXPECT_FALSE(error.empty());
  kb.removeSource("mail:1");
  EXPECT_EQ(kb.documentCount(), 0u);
  kb.unload();
  PhEngine::getInstance().finalize();
}

// A knowledge base made with New keeps what it read: its pieces in a .phkb of
// its own, its settings in the asset. Opened again it answers from them without
// embedding anything again.
TEST(PhKnowledgeBaseResource, ANewOneKeepsWhatItReadAcrossOpens) {
  freshAiServerWithEmbedder(true);
  const auto root = phTestFile("kb-asset");
  std::filesystem::remove_all(root);
  write(root / "assets" / "docs" / "pets.md", "# Pets\n\nthe cat sat");
  PhFilePath::setProjectRoot(root);
  const std::string asset =
      PhFilePath::toUtf8(root / "assets" / "Library.asset");
  const std::string docs = PhFilePath::toUtf8(root / "assets" / "docs");

  int embedded = 0;
  {
    PhResourceServer resources;
    resources.initialize();
    PhAssetServer assets;
    assets.setResourceServer(&resources);
    assets.initialize();
    ASSERT_TRUE(assets.createAsset("KnowledgeBaseResource", asset));
    EXPECT_TRUE(std::filesystem::exists(root / "assets" / "Library.phkb"));

    auto kb = std::dynamic_pointer_cast<PhKnowledgeBaseResource>(
        assets.openAsset(asset));
    ASSERT_NE(kb, nullptr);
    kb->load();
    kb->setProvider("mockembed");
    kb->setSources({docs});
    ASSERT_TRUE(updated(*kb));
    ASSERT_GT(kb->documentCount(), 0u);
    assets.saveAssets();
    embedded = MockEmbedProvider::calls;
    resources.finalize();
  }

  PhResourceServer resources;
  resources.initialize();
  PhAssetServer assets;
  assets.setResourceServer(&resources);
  assets.initialize();
  ASSERT_TRUE(assets.loadAsset(asset));
  auto kb = std::dynamic_pointer_cast<PhKnowledgeBaseResource>(
      assets.openAsset(asset));
  ASSERT_NE(kb, nullptr);
  kb->load();
  ASSERT_TRUE(updated(*kb));
  EXPECT_EQ(MockEmbedProvider::calls, embedded)
      << "read again: " << kb->getStatus().message;
  EXPECT_EQ(kb->provider(), "mockembed");
  EXPECT_EQ(kb->sources(), std::vector<std::string>{docs});
  EXPECT_TRUE(hasPieceOf(*kb, "cat", "pets.md"));
  EXPECT_EQ(MockEmbedProvider::calls, embedded + 1) << "only the question";

  resources.finalize();
  std::filesystem::remove_all(root);
  PhEngine::getInstance().finalize();
}

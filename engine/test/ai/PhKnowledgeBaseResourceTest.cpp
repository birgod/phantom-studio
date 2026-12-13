#include "resource/ai/PhKnowledgeBaseResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhAiTypes.hpp"
#include "os/PhFilePath.hpp"
#include "PhTestDirectories.hpp"
#include "PhTestProviders.hpp"

#include <cstdio>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

class MockEmbedProvider : public PhAiProvider {
public:
  std::string name() const override { return "mockembed"; }
  bool supportsEmbedding() const override { return true; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
  std::vector<float> embed(const std::string &text) override {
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

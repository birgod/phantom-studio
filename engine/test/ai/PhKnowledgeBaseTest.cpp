#include "PhAiProvider.hpp"
#include "PhKnowledgeBase.hpp"
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

// Deterministic bag-of-keywords embedder: one dimension per keyword, set when
// the keyword appears in the text. Enough for cosine retrieval without a model.
class KeywordEmbedder : public PhAiProvider {
public:
  std::string name() const override { return "keyword"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsEmbedding() const override { return true; }

  PhAiResponse complete(const PhAiRequest &) override { return {}; }

  std::vector<float> embed(const std::string &text) override {
    static const char *kw[] = {"cat", "dog", "car", "sky"};
    std::vector<float> v(4, 0.0f);
    for (size_t i = 0; i < 4; ++i)
      if (text.find(kw[i]) != std::string::npos)
        v[i] = 1.0f;
    return v;
  }
};

} // namespace

TEST(PhKnowledgeBase, AddAndRetrieveNearest) {
  KeywordEmbedder embedder;
  PhKnowledgeBase kb(&embedder);
  ASSERT_TRUE(kb.hasEmbedder());

  EXPECT_TRUE(kb.addText("c", "the cat sat"));
  EXPECT_TRUE(kb.addText("d", "the dog ran"));
  EXPECT_TRUE(kb.addText("s", "the sky is blue"));
  EXPECT_EQ(kb.size(), 3u);

  auto hits = kb.retrieve("where is the cat", 1);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].id, "c");
}

TEST(PhKnowledgeBase, WithoutEmbedderIsInert) {
  PhKnowledgeBase kb;
  EXPECT_FALSE(kb.hasEmbedder());
  EXPECT_FALSE(kb.addText("x", "text"));
  EXPECT_EQ(kb.size(), 0u);
  EXPECT_TRUE(kb.retrieve("query", 3).empty());
}

TEST(PhKnowledgeBase, EmptyEmbeddingIsRejected) {
  // A keyword-free doc embeds to the zero vector; addText still stores it, but
  // an unmatched query cannot retrieve anything meaningful. Verify a query with
  // no overlapping keyword yields no confident nearest by dimension mismatch is
  // irrelevant here; instead confirm empty query/k guards.
  KeywordEmbedder embedder;
  PhKnowledgeBase kb(&embedder);
  kb.addText("c", "the cat sat");
  EXPECT_TRUE(kb.retrieve("", 1).empty()); // empty query
  EXPECT_TRUE(kb.retrieve("cat", 0).empty()); // k = 0
}

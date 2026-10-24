#include "PhLlamaModelResource.hpp"
#include "PhLlamaProvider.hpp"
#include <PhAiProvider.hpp>
#include <PhAiTypes.hpp>
#include <PhEngine.hpp>
#include <PhKnowledgeBase.hpp>
#include <PhMemoryVectorIndex.hpp>
#include <PhResourceServer.hpp>
#include <cstdlib>
#include <gtest/gtest.h>

TEST(PhLlamaProviderTest, Metadata) {
  PhLlamaProvider provider;
  EXPECT_EQ(provider.name(), "llama");
  EXPECT_TRUE(provider.supportsTools());
  EXPECT_TRUE(provider.supportsStreaming());
}

TEST(PhLlamaProviderTest, NoModelFailsGracefully) {
  // Temporarily clear the model env for this case, then restore it so other
  // (env-gated) tests in the same process still see it.
  const char *saved = std::getenv("PHANTOM_LLAMA_MODEL");
  const std::string savedVal = saved ? saved : "";
  unsetenv("PHANTOM_LLAMA_MODEL");

  PhLlamaProvider provider;
  PhAiRequest req;
  req.messages.push_back({PhAiRole::User, "hello", {}, {}});
  PhAiResponse res = provider.complete(req);
  EXPECT_FALSE(res.ok);
  EXPECT_FALSE(res.errorMessage.empty());

  if (!savedVal.empty())
    setenv("PHANTOM_LLAMA_MODEL", savedVal.c_str(), 1);
}

// Real generation against a GGUF model. Set PHANTOM_LLAMA_MODEL to a small
// instruct model to run it; skipped otherwise so CI stays green without an
// asset download.
TEST(PhLlamaProviderTest, RealGeneration) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  PhAiRequest req;
  req.temperature = 0.0f; // greedy -> deterministic
  req.maxTokens = 16;
  req.messages.push_back(
      {PhAiRole::User, "Reply with the single word: pong.", {}, {}});
  PhAiResponse res = provider.complete(req);

  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_FALSE(res.message.content.empty());
  EXPECT_EQ(res.message.role, PhAiRole::Assistant);
  EXPECT_GT(res.completionTokens, 0);
}

// Streaming: tokens arrive incrementally and concatenate to the full reply.
TEST(PhLlamaProviderTest, StreamsTokens) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  ASSERT_TRUE(provider.supportsStreaming());
  PhAiRequest req;
  req.temperature = 0.0f;
  req.maxTokens = 16;
  req.messages.push_back({PhAiRole::User, "Tell me a short story.", {}, {}});

  std::string streamed;
  int deltas = 0;
  PhAiResponse res = provider.complete(req, [&](const std::string &delta) {
    streamed += delta;
    ++deltas;
  });

  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_GT(deltas, 0);
  EXPECT_FALSE(streamed.empty());
  // The streamed concatenation contains the (possibly template-parsed) content.
  EXPECT_FALSE(res.message.content.empty());
}

// Tool-aware path: templating with a tool spec + tool-call output parsing. Runs
// against PHANTOM_LLAMA_MODEL (any model) to prove the path executes cleanly; a
// tool-capable instruct model additionally populates toolCalls (verified when
// present). Skipped without a model.
TEST(PhLlamaProviderTest, ToolRequestRuns) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  PhAiRequest req;
  req.temperature = 0.0f;
  req.maxTokens = 64;
  req.messages.push_back(
      {PhAiRole::User, "What is the weather in Tokyo?", {}, {}});
  PhAiToolSpec tool;
  tool.name = "get_weather";
  tool.description = "Get the current weather for a city";
  tool.inputSchema = {{"type", "object"},
                      {"properties", {{"city", {{"type", "string"}}}}},
                      {"required", {"city"}}};
  req.tools.push_back(tool);

  PhAiResponse res = provider.complete(req);
  ASSERT_TRUE(res.ok) << res.errorMessage;

  // If the model emitted a tool call, it must be well-formed for the agent
  // loop.
  if (res.message.toolCalls.is_array() && !res.message.toolCalls.empty()) {
    const auto &call = res.message.toolCalls[0];
    EXPECT_FALSE(call.value("name", std::string()).empty());
    EXPECT_TRUE(call.contains("arguments"));
    EXPECT_TRUE(call.contains("id"));
  }
}

// Embedding + retrieval (RAG foundation). Embeds documents into a vector store
// and retrieves the nearest to a query embedding. Env-gated on a GGUF model.
TEST(PhLlamaProviderTest, EmbedAndRetrieve) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  ASSERT_TRUE(provider.supportsEmbedding());

  const std::vector<float> a = provider.embed("The cat sat on the mat.");
  const std::vector<float> b = provider.embed("A dog ran in the park.");
  ASSERT_FALSE(a.empty());
  ASSERT_EQ(a.size(), b.size()); // consistent embedding dimension

  // Same text embeds identically (deterministic).
  const std::vector<float> a2 = provider.embed("The cat sat on the mat.");
  ASSERT_EQ(a2.size(), a.size());
  double self = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    self += static_cast<double>(a[i]) * a2[i];
  EXPECT_NEAR(self, 1.0, 0.01); // normalized -> cosine ~1

  PhMemoryVectorIndex store;
  store.add("cat", "The cat sat on the mat.", a);
  store.add("dog", "A dog ran in the park.", b);

  auto hits = store.search(provider.embed("Where is the cat?"), 1);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].id, "cat"); // retrieves the cat document
}

// Full RAG retriever wrapper (PhKnowledgeBase) over the real llama embedder:
// add documents, retrieve the nearest for a query. Env-gated on a GGUF model.
TEST(PhLlamaProviderTest, KnowledgeBaseRetrieves) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  PhKnowledgeBase kb(&provider);
  ASSERT_TRUE(kb.hasEmbedder());

  EXPECT_TRUE(kb.addText("cat", "The cat sat on the mat."));
  EXPECT_TRUE(kb.addText("dog", "A dog ran in the park."));
  EXPECT_EQ(kb.size(), 2u);

  auto hits = kb.retrieve("Where is the cat?", 1);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].id, "cat");
}

// A node names a GGUF imported into the project by its asset id; the provider
// runs that file, and lists it among its models.
TEST(PhLlamaProviderTest, RunsAModelAssetNamedByItsId) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || !*model)
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>()->initialize();
  }
  auto *resources = engine.getSubsystem<PhResourceServer>();
  auto asset = resources->createInternal("llama-model-asset", [] {
    return std::make_shared<PhLlamaModelResource>();
  });
  ASSERT_TRUE(asset && asset->loadSource(model));

  PhLlamaProvider provider;
  EXPECT_TRUE(provider.modelsAreLocal());
  PhAiRequest req;
  req.model = "llama-model-asset";
  req.maxTokens = 4;
  req.messages.push_back({PhAiRole::User, "Once upon a time", {}, {}});
  const PhAiResponse res = provider.complete(req);
  EXPECT_TRUE(res.ok) << res.errorMessage;
  resources->destroy("llama-model-asset");
}

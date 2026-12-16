#include <PhEngine.hpp>
#include <ai/PhAiProvider.hpp>
#include <ai/PhAiServer.hpp>
#include <ai/PhAiTypes.hpp>
#include <ai/PhEmbedder.hpp>
#include <ai/PhKnowledgeBase.hpp>
#include <ai/PhMemoryVectorIndex.hpp>
#include <ai/PhStructuredOutput.hpp>
#include <os/PhEnvironment.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResourceServer.hpp>
#include <serialization/PhJsonSchema.hpp>
#include "PhLlamaModelNodes.hpp"
#include "PhLlamaModelResource.hpp"
#include "PhLlamaProvider.hpp"
#include "PhTestProviders.hpp"

#include <cstdlib>
#include <string>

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
  const std::string savedVal =
      PhEnvironment::get("PHANTOM_LLAMA_MODEL").value_or("");
  PhEnvironment::unset("PHANTOM_LLAMA_MODEL");

  PhLlamaProvider provider;
  PhAiRequest req;
  req.messages.push_back({PhAiRole::User, "hello", {}, {}});
  PhAiResponse res = provider.complete(req);
  EXPECT_FALSE(res.ok);
  EXPECT_FALSE(res.errorMessage.empty());

  PhEnvironment::set("PHANTOM_LLAMA_MODEL", savedVal);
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

// A reply held to a JSON Schema by a grammar: it fits the shape from the
// first try, which a small model asked only in words does not always do.
TEST(PhLlamaProviderTest, AReplyIsHeldToTheSchema) {
  const char *model = std::getenv("PHANTOM_LLAMA_MODEL");
  if (!model || *model == '\0')
    GTEST_SKIP() << "PHANTOM_LLAMA_MODEL not set";

  PhLlamaProvider provider;
  ASSERT_TRUE(provider.supportsSchema());
  PhAiRequest req;
  req.temperature = 0.0f;
  req.maxTokens = 128;
  req.schema = PhArchive::fromJson(R"({"type": "object", "properties": {
      "category": {"type": "string", "enum": ["incident", "question"]},
      "urgent": {"type": "boolean"}, "summary": {"type": "string"}},
      "required": ["category", "urgent", "summary"],
      "additionalProperties": false})");
  req.messages.push_back(
      {PhAiRole::User,
       "Sort this message: the server is down and nobody can log in.",
       {},
       {}});
  const PhAiResponse res = provider.complete(req);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  const auto value = phJsonInReply(res.message.content);
  ASSERT_TRUE(value.has_value()) << res.message.content;
  EXPECT_TRUE(phJsonSchemaIssues(*value, req.schema).empty())
      << res.message.content;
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
  tool.inputSchema = PhArchive::object(
      {{"type", "object"},
       {"properties",
        PhArchive::object({{"city", PhArchive::object({{"type", "string"}})}})},
       {"required", PhArchive::array({"city"})}});
  req.tools.push_back(tool);

  PhAiResponse res = provider.complete(req);
  ASSERT_TRUE(res.ok) << res.errorMessage;

  // If the model emitted a tool call, it must be well-formed for the agent
  // loop.
  if (res.message.toolCalls.isArray() && !res.message.toolCalls.empty()) {
    const auto &call = res.message.toolCalls[0];
    EXPECT_FALSE(call.value("name", std::string()).empty());
    EXPECT_TRUE(call.has("arguments"));
    EXPECT_TRUE(call.has("id"));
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

  PhKnowledgeBase kb(phEmbedder(std::make_shared<PhLlamaProvider>()));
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
  if (!engine.findSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>().initialize();
  }
  auto *resources = engine.findSubsystem<PhResourceServer>();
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

// The Llama Model node names its GGUF as an asset, and asks the registered
// provider with what it holds; there is no name field to type into.
TEST(PhLlamaModelNode, NamesItsModelAsAnAsset) {
  auto &engine = PhEngine::getInstance();
  if (!engine.findSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>().initialize();
  }
  if (!engine.findSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.findSubsystem<PhAiServer>();
  if (!PhTestProviders::server().find<PhAiProvider>("llama"))
    PhTestProviders::server().add(std::make_shared<PhLlamaProvider>());
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto asset = std::static_pointer_cast<PhLlamaModelResource>(
      resources->createInternal("llama-node-asset", [] {
        return std::make_shared<PhLlamaModelResource>();
      }));

  PhLlamaModelNode node;
  node.setModelAsset(asset);
  node.setTemperature(0.4f);
  std::string error;
  auto model = node.chatModel(error);
  ASSERT_TRUE(model) << error;
  EXPECT_EQ(model->name(), "llama");
  EXPECT_EQ(model->model(), "llama-node-asset");
  EXPECT_EQ(node.modelAssetChoices().rfind("\tDefault", 0), 0u);

  auto *type = PhTypeRegistry::getType<PhLlamaModelNode>();
  EXPECT_TRUE(type->getProperty("modelAsset"));
  EXPECT_TRUE(type->getProperty("temperature"));
  EXPECT_FALSE(type->getProperty("model"));

  PhLlamaEmbeddingNode embedding;
  EXPECT_TRUE(embedding.embedder(error)) << error;
  resources->destroy("llama-node-asset");
}

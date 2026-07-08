#include "PhLlamaProvider.hpp"
#include <PhAiProvider.hpp>
#include <PhAiTypes.hpp>
#include <cstdlib>
#include <gtest/gtest.h>

TEST(PhLlamaProviderTest, Metadata) {
  PhLlamaProvider provider;
  EXPECT_EQ(provider.name(), "llama");
  EXPECT_EQ(provider.kind(), PhAiProvider::Kind::Api);
  EXPECT_FALSE(provider.supportsStreaming());
}

TEST(PhLlamaProviderTest, NoModelFailsGracefully) {
  // Ensure no model is configured for this case.
#ifdef _WIN32
  _putenv_s("PHANTOM_LLAMA_MODEL", "");
#else
  unsetenv("PHANTOM_LLAMA_MODEL");
#endif
  PhLlamaProvider provider;
  PhAiRequest req;
  req.messages.push_back({PhAiRole::User, "hello", {}, {}});
  PhAiResponse res = provider.complete(req);
  EXPECT_FALSE(res.ok);
  EXPECT_FALSE(res.errorMessage.empty());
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

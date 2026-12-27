#include "resource/ai/PhAiModelResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiOptions.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "PhTestProviders.hpp"

#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

namespace {
namespace fs = std::filesystem;

class TestModel : public PhAiModelResource {
public:
  int changes = 0;

protected:
  void sourceChanged() override { ++changes; }
};

// Runs files on this machine; lists whatever it is told to.
class LocalProvider : public PhAiProvider {
public:
  std::vector<std::string> models;
  bool local = true;
  std::string providerName = "local-test";
  std::string name() const override { return providerName; }
  bool modelsAreLocal() const override { return local; }
  std::string defaultModel() const override {
    return models.empty() ? std::string() : models.front();
  }
  std::vector<std::string> modelNames(std::stop_token) const override {
    return models;
  }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
};

fs::path scratchFile(const std::string &name) {
  const fs::path path = fs::temp_directory_path() / name;
  std::ofstream(path, std::ios::binary) << "0123456789";
  return path;
}

PhResourceServer &resources() {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>().initialize();
  }
  return engine.getSubsystem<PhResourceServer>();
}
} // namespace

// A model asset's id is its file; anything else -- a path, an API's model --
// stands as it is.
TEST(PhAiModelResource, AnIdIsItsFile) {
  const fs::path file = scratchFile("ph-model-test.gguf");
  auto model = std::static_pointer_cast<TestModel>(resources().createInternal(
      "model-asset-id", [] { return std::make_shared<TestModel>(); }));
  ASSERT_TRUE(model);
  ASSERT_TRUE(model->loadSource(file.string()));
  EXPECT_EQ(model->changes, 1);
  EXPECT_EQ(model->fileBytes(), 10u);
  EXPECT_EQ(phAiModelFile("model-asset-id"), file.string());
  EXPECT_EQ(phAiModelFile("gpt-4o-mini"), "gpt-4o-mini");
  EXPECT_EQ(phAiModelFile(""), "");

  // Renamed: the same resource, somewhere else.
  model->sourceMoved("/elsewhere/model.gguf");
  EXPECT_EQ(phAiModelFile("model-asset-id"), "/elsewhere/model.gguf");
  resources().destroy("model-asset-id");
  fs::remove(file);
}

// A local provider's models are asked for each time -- an import shows at
// once -- and read by their file names.
TEST(PhAiModelResource, LocalModelsAreListedFreshAndByName) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.findSubsystem<PhAiServer>();
  auto provider = std::make_shared<LocalProvider>();
  PhTestProviders::server().add(provider);

  EXPECT_EQ(phAiModelOptions("local-test", ""), "\tDefault");
  const fs::path file = scratchFile("ph-small-model.gguf");
  provider->models = {file.string(), "named-elsewhere"};
  const std::string choices = phAiModelOptions("local-test", "");
  EXPECT_NE(choices.find("\tDefault (ph-small-model.gguf)"), std::string::npos)
      << choices;
  EXPECT_NE(choices.find("\n" + file.string() + "\tph-small-model.gguf"),
            std::string::npos)
      << choices;
  EXPECT_NE(choices.find("\nnamed-elsewhere"), std::string::npos) << choices;
  EXPECT_EQ(phAiModelLabel("named-elsewhere"), "named-elsewhere");

  PhTestProviders::server().remove(PhAiProvider::kKind, "local-test");
  fs::remove(file);
}

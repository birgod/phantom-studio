#include "PhAiModelResource.hpp"
#include "PhAiChoices.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiModel.hpp"
#include "PhLlmNode.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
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
  std::vector<std::string> modelNames() const override { return models; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
};

fs::path scratchFile(const std::string &name) {
  const fs::path path = fs::temp_directory_path() / name;
  std::ofstream(path, std::ios::binary) << "0123456789";
  return path;
}

PhResourceServer &resources() {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>()->initialize();
  }
  return *engine.getSubsystem<PhResourceServer>();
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
  EXPECT_EQ(model->getSize(), 10u);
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
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.getSubsystem<PhAiServer>();
  auto provider = std::make_shared<LocalProvider>();
  server->registerProvider(provider);

  EXPECT_EQ(phAiModelChoices("local-test", ""), "\tDefault");
  const fs::path file = scratchFile("ph-small-model.gguf");
  provider->models = {file.string(), "named-elsewhere"};
  const std::string choices = phAiModelChoices("local-test", "");
  EXPECT_NE(choices.find("\tDefault (ph-small-model.gguf)"), std::string::npos)
      << choices;
  EXPECT_NE(choices.find("\n" + file.string() + "\tph-small-model.gguf"),
            std::string::npos)
      << choices;
  EXPECT_NE(choices.find("\nnamed-elsewhere"), std::string::npos) << choices;
  EXPECT_EQ(phAiModelLabel("named-elsewhere"), "named-elsewhere");

  server->unregisterProvider("local-test");
  fs::remove(file);
}

// A provider that runs files here is given an asset, an API a name; the one
// not shown is kept but not sent. A voice detector left built-in has neither.
TEST(PhAiModelResource, ANodeNamesItsModelInTheFieldTheProviderTakes) {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  auto *server = engine.getSubsystem<PhAiServer>();
  auto local = std::make_shared<LocalProvider>();
  auto api = std::make_shared<LocalProvider>();
  api->providerName = "api-test";
  api->local = false;
  server->registerProvider(local);
  server->registerProvider(api);
  auto model = std::static_pointer_cast<TestModel>(resources().createInternal(
      "node-model-asset", [] { return std::make_shared<TestModel>(); }));

  PhGraphAiModel field(PhGraphAiModel::List::Conversation, PhAiNeed::Chat);
  field.name = "gpt-x";
  field.asset = std::shared_ptr<PhAiModelResource>(model);
  EXPECT_EQ(field.field("local-test"), "asset");
  EXPECT_EQ(field.request("local-test"), "node-model-asset");
  EXPECT_EQ(field.field("api-test"), "name");
  EXPECT_EQ(field.request("api-test"), "gpt-x");
  field.asset = PhSharedRef<PhAiModelResource>();
  EXPECT_EQ(field.request("local-test"), ""); // the provider's default

  PhGraphAiModel voice(PhGraphAiModel::List::VoiceDetector,
                       PhAiNeed::VoiceActivity);
  voice.name = "anything";
  EXPECT_EQ(voice.field(""), "");
  EXPECT_EQ(voice.request(""), "");
  EXPECT_EQ(voice.field("local-test"), "asset");

  // The node's rows: an asset reference shown as "model", and the name.
  PhLlmNode node;
  node.setProvider("local-test");
  EXPECT_EQ(node.modelField(), "asset");
  auto *type = PhTypeRegistry::getType<PhLlmNode>();
  auto *asset = type->getProperty("modelAsset");
  ASSERT_TRUE(asset);
  EXPECT_EQ(asset->getMetadata(PhMeta::RefType).toString(), "AiModelResource");
  EXPECT_EQ(asset->getMetadata("label").toString(), "model");
  node.setModelAsset(std::shared_ptr<PhAiModelResource>(model));
  EXPECT_EQ(node.modelAsset().get(), model.get());
  EXPECT_NE(node.modelAssetChoices().find("\tDefault"), std::string::npos);

  resources().destroy("node-model-asset");
  server->unregisterProvider("local-test");
  server->unregisterProvider("api-test");
}

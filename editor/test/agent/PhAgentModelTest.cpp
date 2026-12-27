#include "agent/PhAgentModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <ai/PhAiProvider.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>

#include <QApplication>
#include <QTest>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

struct Asked {
  std::atomic<bool> entered{false};
  std::atomic<bool> answered{false};
};

// A service that takes its time to say which models it has.
class SlowProvider : public PhAiProvider {
public:
  explicit SlowProvider(std::shared_ptr<Asked> asked)
      : _asked(std::move(asked)) {}
  std::string name() const override { return "Slow"; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
  std::vector<std::string> modelNames() const override {
    // The state outlives the provider: what is tested is whether it does.
    const auto asked = _asked;
    asked->entered = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    asked->answered = true;
    return {"slow-1"};
  }

private:
  std::shared_ptr<Asked> _asked;
};

class PhAgentModelTest : public ::testing::Test {
protected:
  static fs::path _root;

  static void SetUpTestSuite() {
    // This process's own: the settings are written there.
    _root = fs::temp_directory_path() /
            ("ph_agent_model_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root);
    PhFilePath::setUserRoot(_root);
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }
};

fs::path PhAgentModelTest::_root;
} // namespace

// A project that does not use a provider's plugin unloads it as it opens, while
// the panel is still asking for the models: the code asked is unmapped right
// after remove() returns.
TEST_F(PhAgentModelTest, AProviderStaysUntilItHasSaidItsModels) {
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  auto asked = std::make_shared<Asked>();
  providers.add(std::make_shared<SlowProvider>(asked));

  PhAgentModel model(nullptr);
  model.setBackend("Slow");
  ASSERT_TRUE(QTest::qWaitFor([&] { return asked->entered.load(); }, 5000));

  const std::weak_ptr<PhAiProvider> provider =
      providers.find<PhAiProvider>("Slow");
  ASSERT_FALSE(asked->answered);
  providers.remove(PhAiProvider::kKind, "Slow");
  EXPECT_TRUE(asked->answered);
  EXPECT_TRUE(provider.expired());

  // What it said is still shown.
  EXPECT_TRUE(QTest::qWaitFor([&] { return !model.modelLoading(); }, 5000));
  EXPECT_TRUE(model.modelNames().contains("slow-1"));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

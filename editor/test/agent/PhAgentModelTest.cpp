#include "agent/PhAgentModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <ai/PhAgentBackend.hpp>
#include <ai/PhAiProvider.hpp>
#include <ai/PhAiSignIn.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>

#include <QApplication>
#include <QTest>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <random>
#include <stop_token>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

// What is asked of the provider below. It outlives the provider: what is tested
// is whether that does.
struct Asked {
  std::atomic<bool> entered{false};
  std::atomic<bool> left{false};
  std::atomic<int> agents{0};

  // As a service that does not answer: until it is told to stop.
  void waitFor(const std::stop_token &stop) {
    entered = true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!stop.stop_requested() &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    left = stop.stop_requested();
  }
};

// Answers "hi"; anything else keeps it busy until it is cancelled.
class SlowAgent : public PhAgentBackend {
public:
  explicit SlowAgent(std::shared_ptr<Asked> asked) : _asked(std::move(asked)) {
    ++_asked->agents;
  }
  ~SlowAgent() override { --_asked->agents; }
  void setChatModel(std::shared_ptr<PhChatModel>) override {}
  void setSystemPrompt(const std::string &) override {}
  void setApprovalCallback(ApprovalCallback) override {}
  void setTools(PhAgentTools) override {}
  void runTurn(const PhAgentTurn &turn, const EventCallback &) override {
    if (turn.message != "hi")
      _asked->waitFor(_stop.get_token());
  }
  void cancel() override { _stop.request_stop(); }
  void reset() override {}
  PhArchive saveState() const override { return {}; }
  void restoreState(const PhArchive &) override {}

private:
  std::shared_ptr<Asked> _asked;
  std::stop_source _stop;
};

class SlowSignIn : public PhAiSignIn {
public:
  explicit SlowSignIn(std::shared_ptr<Asked> asked)
      : _asked(std::move(asked)) {}
  Status status(std::stop_token stop) override {
    _asked->waitFor(stop);
    return {};
  }
  void signIn(const Prompts &, std::stop_token) override {}
  void submitCode(const std::string &) override {}

private:
  std::shared_ptr<Asked> _asked;
};

enum class Slow { Models, Agent, SignIn };

class SlowProvider : public PhAiProvider {
public:
  SlowProvider(Slow slow, std::shared_ptr<Asked> asked)
      : _slow(slow), _asked(std::move(asked)) {}
  std::string name() const override { return "Slow"; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
  std::vector<std::string> modelNames(std::stop_token stop) const override {
    if (_slow == Slow::Models)
      _asked->waitFor(stop);
    return {"slow-1"};
  }
  std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &) override {
    return std::make_unique<SlowAgent>(_asked);
  }
  std::shared_ptr<PhAiSignIn> signIn() const override {
    return _slow == Slow::SignIn ? std::make_shared<SlowSignIn>(_asked)
                                 : nullptr;
  }

private:
  Slow _slow;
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
    PhFilePath::setProjectRoot(_root); // where conversations are saved
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  void add(Slow slow) {
    asked = std::make_shared<Asked>();
    auto provider = std::make_shared<SlowProvider>(slow, asked);
    going = provider;
    providers().add(std::move(provider));
  }
  // As opening a project that does not use its plugin: the code asked is
  // unmapped right after this returns.
  void remove() { providers().remove(PhAiProvider::kKind, "Slow"); }
  static PhProviderServer &providers() {
    return PhEngine::instance().getSubsystem<PhProviderServer>();
  }

  std::shared_ptr<Asked> asked;
  std::weak_ptr<PhAiProvider> going;
};

fs::path PhAgentModelTest::_root;
} // namespace

// The panel is still asking for the models: it is cut short, and over.
TEST_F(PhAgentModelTest, AProviderGoingEndsTheAskingForItsModels) {
  add(Slow::Models);
  PhAgentModel model(nullptr);
  model.setBackend("Slow");
  ASSERT_TRUE(QTest::qWaitFor([&] { return asked->entered.load(); }, 5000));

  remove();
  EXPECT_TRUE(asked->left);
  EXPECT_TRUE(going.expired());
  EXPECT_TRUE(QTest::qWaitFor([&] { return !model.modelLoading(); }, 5000));
}

// The agent is in the middle of its answer.
TEST_F(PhAgentModelTest, AProviderGoingEndsTheTurn) {
  add(Slow::Agent);
  PhAgentModel model(nullptr);
  model.setBackend("Slow");
  model.send("think");
  ASSERT_TRUE(QTest::qWaitFor([&] { return asked->entered.load(); }, 5000));

  remove();
  EXPECT_TRUE(asked->left);
  EXPECT_EQ(asked->agents, 0);
  EXPECT_TRUE(going.expired());
  EXPECT_TRUE(QTest::qWaitFor([&] { return !model.busy(); }, 5000));
}

// It was asked just now: the turn may not have reached the agent yet.
TEST_F(PhAgentModelTest, AProviderGoingEndsATurnThatIsOnlyStarting) {
  for (int i = 0; i < 20; ++i) {
    add(Slow::Agent);
    PhAgentModel model(nullptr);
    model.setBackend("Slow");
    model.send("think");
    std::this_thread::sleep_for(std::chrono::microseconds(i * 50));
    remove();
    EXPECT_EQ(asked->agents, 0);
    EXPECT_TRUE(going.expired());
  }
}

// Its answer is long given, and the conversation still open.
TEST_F(PhAgentModelTest, NothingOfAProviderIsKeptAfterATurn) {
  add(Slow::Agent);
  PhAgentModel model(nullptr);
  model.setBackend("Slow");
  model.send("hi");
  ASSERT_TRUE(QTest::qWaitFor([&] { return !model.busy(); }, 5000));
  ASSERT_EQ(asked->agents, 1);

  remove();
  EXPECT_EQ(asked->agents, 0);
  EXPECT_TRUE(going.expired());
  model.projectChanged();
}

// Whether the person is signed in is asked as the panel is made.
TEST_F(PhAgentModelTest, AProviderGoingEndsTheAskingForItsSignIn) {
  add(Slow::SignIn);
  PhAgentModel model(nullptr);
  model.setBackend("Slow");
  ASSERT_TRUE(QTest::qWaitFor([&] { return asked->entered.load(); }, 5000));

  remove();
  EXPECT_TRUE(asked->left);
  EXPECT_TRUE(going.expired());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhEditor.hpp"
#include "console/PhConsoleModel.hpp"
#include <PhEngine.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhFakeScriptLanguage.hpp"

#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

// Which languages the console offers.
//
// The list used to be every registered language, which put C# behind a prompt
// that could only ever answer "this language has no expression evaluation".
// Nothing was broken enough to fail a test -- the offer simply did not work,
// which is the kind of thing only a person clicking it finds.
namespace {

// The other half of the fake: same shape, but it runs a line.
class EvaluatingLanguage : public PhScriptingLanguage {
public:
  const std::string &getName() override {
    static const std::string name = "evaluating";
    return name;
  }
  const std::string &getExtension() override {
    static const std::string extension = ".eval";
    return extension;
  }
  PhScriptResult runString(const std::string &) override {
    return PhScriptResult::ok();
  }
  PhScriptLanguageCaps caps() const override {
    PhScriptLanguageCaps caps;
    caps.evaluate = true;
    return caps;
  }
};

class PhConsoleLanguagesTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    compiled = std::make_shared<FakeLanguage>();
    interpreted = std::make_shared<EvaluatingLanguage>();
    server->registerLanguage(compiled);
    server->registerLanguage(interpreted);
  }

  void TearDown() override {
    if (server) {
      server->unregisterLanguage(compiled->getName());
      server->unregisterLanguage(interpreted->getName());
    }
    compiled.reset();
    interpreted.reset();
  }

  PhScriptingServer *server = nullptr;
  // Declares classes, evaluates nothing -- C#'s shape.
  std::shared_ptr<FakeLanguage> compiled;
  std::shared_ptr<EvaluatingLanguage> interpreted;
};

TEST_F(PhConsoleLanguagesTest, ALanguageThatCannotEvaluateIsNotOffered) {
  PhConsoleModel model;

  EXPECT_FALSE(model.languages().contains(QStringLiteral("fake")));
  // And not because the filter dropped everything.
  EXPECT_TRUE(model.languages().contains(QStringLiteral("evaluating")));
}

TEST_F(PhConsoleLanguagesTest, TheSelectedLanguageIsOneThatCanEvaluate) {
  PhConsoleModel model;

  // Not "it is python" -- which language is loaded is a build option, and the
  // console's promise is about what the selection can do, not its name.
  EXPECT_TRUE(server->languageCaps(model.language().toStdString()).evaluate);
}

TEST_F(PhConsoleLanguagesTest,
       SelectingALanguageThatCannotEvaluateDoesNotTake) {
  PhConsoleModel model;

  // QML picks from `languages`, so this is a script or a stale setting asking
  // for something no longer on offer. It does not leave the console pointed at
  // a prompt that cannot answer.
  model.setLanguage(QStringLiteral("fake"));

  EXPECT_NE(model.language(), QStringLiteral("fake"));
  EXPECT_TRUE(server->languageCaps(model.language().toStdString()).evaluate);
}

TEST_F(PhConsoleLanguagesTest, CSharpIsNotOffered) {
  // The case that started this. Skipped rather than faked when the plugin is
  // out of the build, because a stand-in would only re-test the rule above.
  if (!server->languageCaps("csharp").classes)
    GTEST_SKIP() << "PhantomDotNet is not in this build";

  PhConsoleModel model;

  EXPECT_FALSE(model.languages().contains(QStringLiteral("csharp")));
}

} // namespace

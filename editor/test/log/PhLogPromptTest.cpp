#include "log/PhLogPrompt.hpp"

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "log/PhLogPanelModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhFakeScriptLanguage.hpp"
#include <PhEngineConfig.hpp>

#include <QApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

// The other half of the fake: same shape, but it runs a line.
class EvaluatingLanguage : public PhScriptingLanguage {
public:
  explicit EvaluatingLanguage(std::string name = "evaluating")
      : _name(std::move(name)), _extension("." + _name) {}

  const std::string &name() override { return _name; }
  const std::string &extension() override { return _extension; }

  PhScriptResult runString(const std::string &code) override {
    ran.push_back(code);
    if (code == "fail") {
      PhScriptResult result = PhScriptResult::fail("no such name");
      result.output = "got this far\n";
      return result;
    }
    PhScriptResult result = PhScriptResult::ok();
    if (code == "print")
      result.output = "one\r\ntwo\n";
    else if (code == "number")
      result.value = int64_t(42);
    else if (code == "map")
      result.value = std::make_shared<std::map<std::string, PhVariant>>(
          std::map<std::string, PhVariant>{{"on", true},
                                           {"name", std::string("Cue")}});
    else if (code == "object")
      result.value = object;
    return result;
  }
  PhScriptResult runStringWithContext(const std::string &code,
                                      const PhScriptContext &context) override {
    scopes.push_back(context.value(PhScriptContext::ScopeName).toString());
    return runString(code);
  }
  PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context) override {
    scopes.push_back(context.value(PhScriptContext::ScopeName).toString());
    std::vector<PhScriptCompletion> items;
    const size_t begin = code.rfind(' ') + 1; // 0 when there is none
    for (const std::string &word : words)
      items.push_back({.text = word,
                       .kind = "function",
                       .replacementStart = static_cast<int64_t>(begin),
                       .replacementEnd = cursor});
    return PhScriptCompletionResult::ok(items);
  }
  PhScriptLanguageCaps caps() const override {
    PhScriptLanguageCaps caps;
    caps.evaluate = true;
    return caps;
  }

  std::vector<std::string> ran;
  std::vector<std::string> scopes;
  std::vector<std::string> words{"start", "stop"};
  std::shared_ptr<PhObject> object = std::make_shared<PhObject>();

private:
  std::string _name;
  std::string _extension;
};

class PhLogPromptTest : public ::testing::Test {
protected:
  static fs::path _root;

  static void SetUpTestSuite() {
    // This process's own: the panel's toggles are written there.
    _root = fs::temp_directory_path() /
            ("ph_log_prompt_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root);
    PhFilePath::setUserRoot(_root);
    // Without plugins: the languages are the ones registered here.
    PhEngineConfig config;
    config.safeMode = true;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    server->registerLanguage(compiled);
    server->registerLanguage(interpreted);
    prompt.refreshLanguages();
    ASSERT_EQ(prompt.language(), "evaluating");
  }
  void TearDown() override {
    server->unregisterLanguage(compiled->name());
    server->unregisterLanguage(interpreted->name());
  }

  // What the list shows, top to bottom.
  QStringList rows() {
    // Not processEvents(): on GLib's loop its first turn may end before it gets
    // to what was queued.
    QCoreApplication::sendPostedEvents();
    QStringList texts;
    for (int i = 0; i < log.rowCount(); ++i)
      texts
          << log.data(log.index(i, 0), PhLogPanelModel::MessageRole).toString();
    return texts;
  }
  int levelOf(int row) {
    return log.data(log.index(row, 0), PhLogPanelModel::LevelRole).toInt();
  }

  PhScriptingServer *server = nullptr;
  // Declares classes, evaluates nothing -- C#'s shape.
  std::shared_ptr<FakeLanguage> compiled = std::make_shared<FakeLanguage>();
  std::shared_ptr<EvaluatingLanguage> interpreted =
      std::make_shared<EvaluatingLanguage>();
  PhLogPanelModel log;
  PhLogPrompt prompt{&log};
};

fs::path PhLogPromptTest::_root;

// The panel as the window shows it.
class PhLogPromptQmlTest : public PhLogPromptTest {
protected:
  void SetUp() override {
    PhLogPromptTest::SetUp();
    ASSERT_TRUE(theme.load("dark"));
    engine.addImageProvider("phicon", new PhIconProvider);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
    engine.rootContext()->setContextProperty("logModel", &log);
    engine.rootContext()->setContextProperty("logPrompt", &prompt);
    QQmlComponent component(&engine, QUrl("qrc:/src/log/LogPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr);
    panel->setParentItem(window.contentItem());
    window.resize(800, 400);
    panel->setSize({800, 400});
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
    input = under(panel.get(), "promptInput");
    ASSERT_NE(input, nullptr);
    input->forceActiveFocus();
    window.requestActivate();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  }
  void TearDown() override {
    panel.reset();
    PhLogPromptTest::TearDown();
  }

  void settle() {
    QCoreApplication::processEvents();
    window.grabWindow();
  }
  void type(const QString &text) {
    for (const QChar ch : text)
      QTest::keyClick(&window, ch.toLatin1());
    settle();
  }
  void press(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
    QTest::keyClick(&window, key, modifiers);
    settle();
  }
  QString typed() const { return input->property("text").toString(); }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }

  PhTheme theme;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
  QQuickItem *input = nullptr;
};

} // namespace

TEST_F(PhLogPromptTest, ALanguageThatCannotEvaluateIsNotOffered) {
  EXPECT_FALSE(prompt.languages().contains("fake"));
  EXPECT_TRUE(prompt.languages().contains("evaluating"));
  // Asked for all the same, by a stale setting: not taken.
  prompt.setLanguage("fake");
  EXPECT_EQ(prompt.language(), "evaluating");
}

// The console this replaced read the languages once, as the window was built:
// the project's plugins came later, and it had none for good.
TEST_F(PhLogPromptTest, ALanguageThatComesWithAPluginIsOffered) {
  auto late = std::make_shared<EvaluatingLanguage>("late");
  auto &plugins = PhEngine::instance().getSubsystem<PhPluginServer>();
  server->registerLanguage(late);
  EXPECT_FALSE(prompt.languages().contains("late"));
  plugins.changed().notify({});
  EXPECT_TRUE(prompt.languages().contains("late"));

  prompt.setLanguage("late");
  server->unregisterLanguage("late");
  plugins.changed().notify({});
  EXPECT_FALSE(prompt.languages().contains("late"));
  EXPECT_NE(prompt.language(), "late");
}

TEST_F(PhLogPromptTest, WhatWasTypedAndItsAnswerAreInTheLog) {
  prompt.run("print");
  EXPECT_EQ(rows(), QStringList({">>> print", "one", "two"}));
  log.clear();
  prompt.run("number");
  EXPECT_EQ(rows(), QStringList({">>> number", "42"}));
  log.clear();
  prompt.run("a\nb");
  EXPECT_EQ(rows(), QStringList({">>> a\n... b"}));
  log.clear();
  prompt.run("  \n");
  EXPECT_TRUE(rows().isEmpty());
}

TEST_F(PhLogPromptTest, AValueReadsAsWhatItIs) {
  prompt.run("map");
  EXPECT_EQ(rows().value(1), R"({"name":"Cue","on":true})");
  log.clear();
  // An object by its type and id, which is how the rest of it is asked for.
  prompt.run("object");
  const QString text = rows().value(1);
  EXPECT_TRUE(text.startsWith("Object ")) << text.toStdString();
  EXPECT_TRUE(text.contains(QString::fromStdString(interpreted->object->id())))
      << text.toStdString();
}

TEST_F(PhLogPromptTest, AFailureIsAnErrorAfterWhatWasPrinted) {
  prompt.run("fail");
  EXPECT_EQ(rows(), QStringList({">>> fail", "got this far", "no such name"}));
  EXPECT_EQ(levelOf(2), static_cast<int>(PhLog::Level::Error));
  // A typing mistake is not the engine's trouble: nothing counts it.
  EXPECT_EQ(log.errorCount(), 0);
  EXPECT_TRUE(log.lastProblem().isEmpty());
}

TEST_F(PhLogPromptTest, AnAnswerShowsWhateverTheTogglesSay) {
  log.setShowInfo(false);
  log.setCollapse(true);
  log.appendEntry(static_cast<int>(PhLog::Level::Info), "12:00:00", "engine",
                  {}, 0);
  prompt.run("number");
  prompt.run("number");
  EXPECT_EQ(rows(), QStringList({">>> number", "42", ">>> number", "42"}));
  log.setCollapse(false);
  log.setShowInfo(true);
  EXPECT_EQ(rows().size(), 5);
}

TEST_F(PhLogPromptTest, EveryLineRunsInTheSameScope) {
  prompt.run("one");
  prompt.run("two");
  prompt.complete("st", 2);
  ASSERT_EQ(interpreted->scopes.size(), 3u);
  EXPECT_FALSE(interpreted->scopes[0].empty());
  EXPECT_EQ(interpreted->scopes[1], interpreted->scopes[0]);
  EXPECT_EQ(interpreted->scopes[2], interpreted->scopes[0]);
}

TEST_F(PhLogPromptTest, HistoryGoesBackAndReturnsTheDraft) {
  EXPECT_EQ(prompt.previousHistory("draft"), "draft");
  prompt.run("one");
  prompt.run("two");
  prompt.run("two");
  EXPECT_EQ(prompt.previousHistory("draft"), "two");
  EXPECT_EQ(prompt.previousHistory("two"), "one");
  EXPECT_EQ(prompt.previousHistory("one"), "one");
  EXPECT_EQ(prompt.nextHistory("one"), "two");
  EXPECT_EQ(prompt.nextHistory("two"), "draft");
  EXPECT_EQ(prompt.nextHistory("draft"), "draft");
}

// Languages count in UTF-8 and the prompt in UTF-16.
TEST_F(PhLogPromptTest, ACompletionLandsWhereItBelongsAfterOtherScripts) {
  const QString code = QString::fromUtf8("\"\xE5\x85\x89\" st");
  const QVariantList items = prompt.complete(code, int(code.size()));
  ASSERT_EQ(items.size(), 2);
  EXPECT_EQ(items[0].toMap().value("text").toString(), "start");
  EXPECT_EQ(items[0].toMap().value("replacementStart").toInt(), 4);
  EXPECT_EQ(items[0].toMap().value("replacementEnd").toInt(), 6);
}

TEST_F(PhLogPromptQmlTest, EnterRunsAndShiftEnterAddsALine) {
  type("number");
  press(Qt::Key_Return);
  EXPECT_EQ(interpreted->ran, std::vector<std::string>({"number"}));
  EXPECT_EQ(typed(), "");
  EXPECT_EQ(rows(), QStringList({">>> number", "42"}));

  type("a");
  press(Qt::Key_Return, Qt::ShiftModifier);
  type("b");
  EXPECT_EQ(typed(), "a\nb");
  press(Qt::Key_Return);
  EXPECT_EQ(interpreted->ran.back(), "a\nb");

  // From the first line up, the one before; down again, what was being typed.
  type("dr");
  press(Qt::Key_Up);
  EXPECT_EQ(typed(), "a\nb");
  press(Qt::Key_Down);
  EXPECT_EQ(typed(), "dr");
}

TEST_F(PhLogPromptQmlTest, TabCompletes) {
  type("x st");
  press(Qt::Key_Tab);
  EXPECT_EQ(typed(), "x st"); // two to choose from
  press(Qt::Key_Down);
  press(Qt::Key_Return);
  EXPECT_EQ(typed(), "x stop");
  EXPECT_TRUE(interpreted->ran.empty());

  interpreted->words = {"start"};
  press(Qt::Key_Tab);
  EXPECT_EQ(typed(), "x start");

  // What was offered goes with the text it was for.
  interpreted->words = {"start", "stop"};
  press(Qt::Key_Tab);
  type("e");
  press(Qt::Key_Return);
  EXPECT_EQ(interpreted->ran, std::vector<std::string>({"x starte"}));
}

// Python's completer answers no word with a tab, which the next line run then
// began with: an indentation error.
TEST_F(PhLogPromptQmlTest, TabWithNoWordCompletesNothing) {
  interpreted->words = {"start"};
  press(Qt::Key_Tab);
  EXPECT_EQ(typed(), "");
  type("if x:");
  press(Qt::Key_Tab);
  EXPECT_EQ(typed(), "if x:");
  press(Qt::Key_Return, Qt::ShiftModifier);
  press(Qt::Key_Tab);
  EXPECT_EQ(typed(), "if x:\n    ");
}

TEST_F(PhLogPromptQmlTest, ItIsThereOnlyWhileALanguageCanRunALine) {
  const QQuickItem *row = under(panel.get(), "prompt");
  ASSERT_NE(row, nullptr);
  EXPECT_TRUE(row->isVisible());
  server->unregisterLanguage("evaluating");
  PhEngine::instance().getSubsystem<PhPluginServer>().changed().notify({});
  EXPECT_FALSE(row->isVisible());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  // The editor's own. The Mac's draws with controls of the Mac, which are not
  // there without its display.
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

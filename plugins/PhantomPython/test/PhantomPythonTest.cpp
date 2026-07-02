#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhEngine.hpp>
#include <PhScriptNode.hpp>
#include <chrono>
#include <gtest/gtest.h>
#include <scripting/PhScriptTypes.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <thread>

namespace {

bool waitForDone(PhScriptNode &node) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 5 && outs[5]->value().isValid() &&
        outs[5]->value().toInteger() > 0)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

} // namespace

class PhantomPythonTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize()) {
      FAIL() << "Failed to initialize PhEngine";
    }
  }

  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    scriptingServer = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
    if (!scriptingServer || !scriptingServer->hasLanguage("python")) {
      FAIL() << "Python not available";
    }
  }

  PhScriptingServer *scriptingServer = nullptr;
};

TEST_F(PhantomPythonTest, ImportModule) {
  scriptingServer->executeString(R"(
import PhEngine
print("SUCCESS: PhEngine module imported")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, ListRegisteredTypes) {
  scriptingServer->executeString(R"(
import PhEngine
types = [name for name in dir(PhEngine) if not name.startswith('_')]
print(f"Found {len(types)} registered types")
for t in types[:10]:
    print(f"  - {t}")
if len(types) > 10:
    print(f"  ... and {len(types) - 10} more")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, SingletonBehavior) {
  scriptingServer->executeString(R"(
import PhEngine
engine1 = PhEngine.PhEngine()
engine2 = PhEngine.PhEngine()
print(f"Singleton check: {engine1 is engine2}")
assert engine1 is engine2, "Singleton failed"
)",
                                 "python");
}

TEST_F(PhantomPythonTest, CallMethods) {
  scriptingServer->executeString(R"(
import PhEngine
engine = PhEngine.PhEngine()
methods = [m for m in dir(engine) if not m.startswith('_') and callable(getattr(engine, m))]
print(f"Available methods: {methods}")
assert 'initialize' in methods
assert 'finalize' in methods
)",
                                 "python");
}

TEST_F(PhantomPythonTest, CheckRegisteredServers) {
  scriptingServer->executeString(R"(
import PhEngine
servers = ['PhEngine', 'PhScriptingServer', 'PhGpuServer',
           'PhResourceServer', 'PhPluginServer']
for name in servers:
    assert hasattr(PhEngine, name), f"{name} not found"
    print(f"✓ {name}")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, RunStringCapturesStdout) {
  PhScriptResult result =
      scriptingServer->runString("print('hello from python')", "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_NE(result.output.find("hello from python"), std::string::npos);
  EXPECT_TRUE(result.error.empty());
}

TEST_F(PhantomPythonTest, RunStringCapturesFailureOutput) {
  PhScriptResult result = scriptingServer->runString(R"(
import sys
print('before failure')
print('warning stream', file=sys.stderr)
raise RuntimeError('boom')
)",
                                                     "python");

  EXPECT_FALSE(result.success);
  EXPECT_NE(result.output.find("before failure"), std::string::npos);
  EXPECT_NE(result.error.find("warning stream"), std::string::npos);
  EXPECT_NE(result.diagnostic.find("boom"), std::string::npos);
}

TEST_F(PhantomPythonTest, ConsoleSessionRunsPython) {
  auto *consoleServer = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  ASSERT_NE(consoleServer, nullptr);

  const std::string sessionId = "phantom-python-console-test";
  consoleServer->closeSession(sessionId);
  auto session = consoleServer->createSession(sessionId);
  ASSERT_TRUE(session);
  session->setLanguage("python");

  PhConsoleEntry entry =
      session->submit("__phantom_console_value = 6 * 7\n"
                      "print(f'answer {__phantom_console_value}')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_EQ(entry.language, "python");
  EXPECT_NE(entry.output.find("answer 42"), std::string::npos);
  EXPECT_TRUE(entry.error.empty());
  EXPECT_TRUE(entry.diagnostic.empty());

  PhConsoleEntry second = session->submit("print(__phantom_console_value)");
  ASSERT_TRUE(second.success) << second.diagnostic;
  EXPECT_NE(second.output.find("42"), std::string::npos);
  EXPECT_EQ(session->entries().size(), 2u);

  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ScriptNodeRunsPython) {
  PhScriptNode node;
  node.setLanguage("python");
  node.setScript("print('hello from script node')");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  auto outs = node.getOutputs();
  ASSERT_GT(outs.size(), 4u);
  EXPECT_TRUE(outs[1]->value().toBool());
  EXPECT_NE(outs[2]->value().toString().find("hello from script node"),
            std::string::npos);
  EXPECT_TRUE(outs[3]->value().toString().empty());
  EXPECT_TRUE(outs[4]->value().toString().empty());

  node.stop();
}

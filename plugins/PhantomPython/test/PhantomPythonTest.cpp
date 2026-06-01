#include <PhEngine.hpp>
#include <gtest/gtest.h>
#include <scripting/PhScriptingServer.hpp>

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
servers = ['PhEngine', 'PhScriptingServer', 'PhGraphicsServer',
           'PhResourceServer', 'PhPluginServer']
for name in servers:
    assert hasattr(PhEngine, name), f"{name} not found"
    print(f"✓ {name}")
)",
                                 "python");
}

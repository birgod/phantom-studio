#include <PhEngine.hpp>
#include <core/PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <scripting/PhScriptingServer.hpp>

class PhantomPythonTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngine &engine = PhEngine::getInstance();
    if (!engine.initialize()) {
      FAIL() << "Failed to initialize PhEngine";
    }
  }

  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    scriptingServer = PhEngine::getInstance().getServer<PhScriptingServer>();
    if (!scriptingServer) {
      FAIL() << "PhScriptingServer not found";
    }

    if (!scriptingServer->hasLanguage("python")) {
      FAIL() << "Python not available";
    }
  }

  PhScriptingServer *scriptingServer = nullptr;
};

TEST_F(PhantomPythonTest, ImportPhEngineModule) {
  scriptingServer->executeString(R"(
try:
    import PhEngine
    print("SUCCESS: PhEngine module imported")
except ImportError as e:
    print(f"FAILED: Could not import PhEngine: {e}")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, ListRegisteredTypes) {
  scriptingServer->executeString(R"(
import PhEngine
print("Checking for registered types...")

registered_classes = []
for name in dir(PhEngine):
    if not name.startswith('_'):
        registered_classes.append(name)

print(f"Found {len(registered_classes)} items in PhEngine module:")
for cls_name in registered_classes[:10]:
    print(f"  - {cls_name}")

if len(registered_classes) > 10:
    print(f"  ... and {len(registered_classes) - 10} more")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, AccessEngineSingleton) {
  scriptingServer->executeString(R"(
import PhEngine

try:
    engine = PhEngine.PhEngine()
    print(f"SUCCESS: Got PhEngine instance: {type(engine)}")

    engine2 = PhEngine.PhEngine()
    print(f"Singleton check: Same instance? {engine is engine2}")

except Exception as e:
    print(f"FAILED: Could not create PhEngine instance: {e}")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, CheckRegisteredEnums) {
  scriptingServer->executeString(R"(
import PhEngine

try:
    if hasattr(PhEngine, 'TestStatus'):
        status = PhEngine.TestStatus
        print(f"SUCCESS: Found TestStatus enum")
        print(f"  Enum values: {list(status.__members__.keys())}")
    else:
        print("TestStatus enum not found")
except Exception as e:
    print(f"Error checking for enums: {e}")

try:
    if hasattr(PhEngine, 'TestFlags'):
        flags = PhEngine.TestFlags
        print(f"SUCCESS: Found TestFlags enum")
    else:
        print("TestFlags enum not found")
except Exception as e:
    print(f"Error checking for flags: {e}")
)",
                                 "python");
}

TEST_F(PhantomPythonTest, CallEngineMethods) {
  scriptingServer->executeString(R"(
import PhEngine

try:
    engine = PhEngine.PhEngine()

    methods = [m for m in dir(engine) if not m.startswith('_') and callable(getattr(engine, m))]
    print(f"Available methods on PhEngine: {methods}")

    if hasattr(engine, 'initialize'):
        result = engine.initialize()
        print(f"Called initialize(): {result}")

except Exception as e:
    print(f"Error calling methods: {e}")
    import traceback
    traceback.print_exc()
)",
                                 "python");
}

TEST_F(PhantomPythonTest, CheckRegisteredClasses) {
  scriptingServer->executeString(R"(
import PhEngine

expected_classes = [
    'PhEngine',
    'PhScriptingServer',
    'PhGraphicsServer',
    'PhResourceServer',
    'PhPluginServer'
]

for class_name in expected_classes:
    if hasattr(PhEngine, class_name):
        print(f"✓ {class_name} is registered")
    else:
        print(f"✗ {class_name} NOT found")
)",
                                 "python");
}

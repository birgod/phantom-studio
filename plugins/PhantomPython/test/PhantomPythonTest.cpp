#include <PhAssetServer.hpp>
#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhNode2d.hpp>
#include <PhResourceServer.hpp>
#include <PhScriptComponent2d.hpp>
#include <PhScriptNode.hpp>
#include <PhScriptResource.hpp>
#include <PhTextResource.hpp>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <scripting/PhScriptTypes.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <thread>
#include <vector>

namespace {

bool waitForDone(PhScriptNode &node) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 6 && outs[6]->value().isValid() &&
        outs[6]->value().toInteger() > 0)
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

TEST_F(PhantomPythonTest, ReflectionIntrospection) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

types = PhEngine.list_types()
assert "PhConsoleSession" in types
assert PhEngine.has_type("PhConsoleSession")
assert not PhEngine.has_type("__missing_type__")

desc = PhEngine.describe_type("PhConsoleSession")
assert desc["name"] == "PhConsoleSession"
assert "Reflected Phantom type" in desc["doc"]
assert desc["singleton"] is False
assert desc["container"] is False
assert desc["containerKind"] is None
assert len(desc["constructors"]) >= 1
assert "PhConsoleSession(" in desc["constructors"][0]["signature"]
assert desc["constructors"][0]["textSignature"].startswith("(")

properties = {p["name"]: p for p in desc["properties"]}
assert "language" in properties
assert properties["entries"]["readOnly"] is True
assert "pythonType" in properties["language"]
assert "Reflected" in properties["language"]["doc"], properties["language"]

methods = {m["name"]: m for m in desc["methods"]}
assert "submit" in methods
assert methods["submit"]["static"] is False
assert len(methods["submit"]["parameters"]) == 1
assert methods["submit"]["parameters"][0]["pythonType"] == "str", methods["submit"]
assert "submit(self, code: str)" in methods["submit"]["signature"], methods["submit"]
assert methods["submit"]["textSignature"] == "(self, code)", methods["submit"]
assert "Reflected instance method" in methods["submit"]["doc"], methods["submit"]
assert methods["submit"]["pythonReturnType"] == "PhConsoleEntry", methods["submit"]
assert methods["submit"]["declaringType"] == "PhConsoleSession"

all_methods = {m["name"]: m for m in desc["allMethods"]}
assert "submit" in all_methods
assert "isA" in all_methods
assert all_methods["isA"]["declaringType"] == "PhObject"

all_properties = {p["name"]: p for p in desc["allProperties"]}
assert "language" in all_properties
assert "id" in all_properties
assert all_properties["id"]["declaringType"] == "PhObject"

session = PhEngine.PhConsoleSession()
session_repr = repr(session)
assert "PhConsoleSession" in session_repr
assert "id=" in session_repr
assert str(session) == session_repr
session_dir = dir(session)
assert "language" in session_dir
assert "submit" in session_dir
assert "isA" in session_dir
object_desc = PhEngine.describe_object(session)
assert object_desc["name"] == "PhConsoleSession"
object_methods = {m["name"]: m for m in object_desc["methods"]}
assert "submit" in object_methods

sequential_desc = PhEngine.describe_type(properties["entries"]["type"])
assert sequential_desc["container"] is True, sequential_desc
assert sequential_desc["containerKind"] == "sequential", sequential_desc
assert sequential_desc["elementType"] is not None, sequential_desc
assert sequential_desc["pythonElementType"] is not None, sequential_desc
assert "keyType" in sequential_desc
assert "pythonValueType" in sequential_desc

language_property = PhEngine.describe_property(session, "language")
assert language_property["name"] == "language"
assert language_property["declaringType"] == "PhConsoleSession"
assert language_property["readOnly"] is False
assert "pythonType" in language_property
assert "language:" in language_property["doc"]

submit_method = PhEngine.describe_method("PhConsoleSession", "submit")
assert submit_method["name"] == "submit"
assert submit_method["declaringType"] == "PhConsoleSession"
assert len(submit_method["parameters"]) == 1
assert submit_method["parameters"][0]["name"] == "code"
assert submit_method["signature"] == methods["submit"]["signature"]

base_method = PhEngine.describe_method(session, "isA")
assert base_method["name"] == "isA"
assert base_method["declaringType"] == "PhObject"

try:
    PhEngine.describe_type("__missing_type__")
    raise AssertionError("expected unknown type failure")
except RuntimeError as e:
    assert "__missing_type__" in str(e)

try:
    PhEngine.describe_object(object())
    raise AssertionError("expected non-reflected object failure")
except RuntimeError as e:
    assert "reflected Phantom type" in str(e)

try:
    PhEngine.describe_method(session, "__missing_method__")
    raise AssertionError("expected unknown method failure")
except RuntimeError as e:
    assert "__missing_method__" in str(e)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectionDocstringsExposeSignatures) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

type_doc = PhEngine.PhConsoleSession.__doc__
assert "PhConsoleSession" in type_doc
assert "submit(code:" in type_doc
assert "language:" in type_doc

method_doc = PhEngine.PhConsoleSession.submit.__doc__
assert "submit(self, code:" in method_doc
assert "Reflected instance method" in method_doc
assert PhEngine.PhConsoleSession.submit.__text_signature__ == "(self, code)"

property_doc = PhEngine.PhConsoleSession.language.__doc__
assert "language:" in property_doc
assert "read/write" in property_doc
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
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

TEST_F(PhantomPythonTest, ReflectedObjectReturnIsWrappedWithoutConstruction) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

date = PhEngine.PhDateTime.fromUnixSeconds(0)
assert date.__class__.__name__ == "PhDateTime"
assert date.toIso8601().startswith("1970-")

server = PhEngine.PhConsoleServer()
session = server.createSession("python-return-wrapper-test")
assert session.__class__.__name__ == "PhConsoleSession"
session.language = "python"
session.prompt = "wrapped> "
same_session = server.getSession("python-return-wrapper-test")
assert same_session.__class__.__name__ == "PhConsoleSession"
assert same_session.language == "python"
assert same_session.prompt == "wrapped> "
server.closeSession("python-return-wrapper-test")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectedMethodsAcceptKeywordArguments) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

server = PhEngine.PhConsoleServer()
session = server.createSession(id="python-keyword-args-test")
session.language = "python"

entry = session.submit(code="print('keyword args ok')")
assert entry.success
assert "keyword args ok" in entry.output

same = server.getSession(id="python-keyword-args-test")
assert same.language == "python"

try:
    session.submit(text="bad")
    raise AssertionError("expected keyword failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "unexpected keyword" in msg

server.closeSession(id="python-keyword-args-test")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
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

TEST_F(PhantomPythonTest, EngineGetsSubsystemByTypeName) {
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
  ASSERT_NE(resourceServer, nullptr);

  const std::string resourceId = "python-subsystem-script-resource";
  resourceServer->destroy(resourceId);
  auto resource = resourceServer->create<PhScriptResource>(resourceId);
  ASSERT_TRUE(resource);
  resource->setCode("print('from resource server')");

  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

engine = PhEngine.PhEngine()
subsystems = engine.getSubsystemTypeNames()
assert len(subsystems) <= engine.getSubsystemCount()
assert "PhResourceServer" in subsystems
assert "PhAssetServer" in subsystems
for subsystem_name in subsystems:
    assert engine.hasSubsystem(subsystem_name)
    assert engine.getSubsystem(subsystem_name) is not None
assert engine.hasSubsystem("PhResourceServer")
assert engine.hasSubsystem("PhAssetServer")
assert not engine.hasSubsystem("__MissingSubsystem")

resource_server = engine.getSubsystem("PhResourceServer")
assert resource_server is not None
assert resource_server.typeName == "PhResourceServer"
assert resource_server.isCreated("python-subsystem-script-resource")

resource = resource_server.getById("python-subsystem-script-resource")
assert resource is not None
assert resource.typeName == "PhScriptResource"
assert resource.isA("PhScriptResource")
assert resource.code == "print('from resource server')"
resource.code = "print('updated through subsystem lookup')"
run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "updated through subsystem lookup" in run_result.output

asset_server = engine.getSubsystem("PhAssetServer")
assert asset_server is not None
assert "PhScriptResource" in asset_server.availableAssetTypes()

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "engine", "subsystems", "resource_server", "resource", "run_result",
    "asset_server", "_phantom_cleanup")
)PY",
                                                     "python");

  resourceServer->destroy(resourceId);
  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, AssetServerSnapshotsArePythonAccessible) {
  auto *assetServer = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonAssetServerTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "python_snapshot.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("PhScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  const PhAsset *created =
      assetServer->getByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhEngine

asset_server = PhEngine.PhEngine().getSubsystem("PhAssetServer")
paths = asset_server.assetPaths()
assert assetPath in paths
typed_paths = asset_server.assetPathsOfType("PhScriptResource")
assert assetPath in typed_paths

asset = asset_server.assetByPath(assetPath)
assert asset.isValid()
assert asset.id == assetId
assert asset.type == "PhScriptResource"
assert asset.mode == "internal"
assert asset.originalName == "python_snapshot"

asset_from_id = asset_server.assetById(assetId)
assert asset_from_id.isValid()
assert asset_from_id.source == asset.source

missing = asset_server.assetByPath(assetPath + ".missing")
assert not missing.isValid()

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "asset_server", "paths", "typed_paths", "asset", "asset_from_id",
    "missing", "_phantom_cleanup")
)PY",
                                            "python", context);

  assetServer->unloadAsset(PhFilePath::toUtf8(assetPath));
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest,
       AssetServerCanOpenAndPersistScriptResourceFromPython) {
  auto *assetServer = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
  ASSERT_NE(assetServer, nullptr);
  ASSERT_NE(resourceServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root = std::filesystem::temp_directory_path() /
                    "PhantomPythonAssetServerOpenTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "python_open.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("PhScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  const PhAsset *created =
      assetServer->getByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhEngine

engine = PhEngine.PhEngine()
asset_server = engine.getSubsystem("PhAssetServer")
resource_server = engine.getSubsystem("PhResourceServer")

assert asset_server.openAsset(assetPath, resource_server)
resource = resource_server.getById(assetId)
assert resource is not None
assert resource.typeName == "PhScriptResource"
resource.code = "print('persisted from python asset server')"
resource.language = "python"

run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "persisted from python asset server" in run_result.output

asset_server.saveInstanceAssets(resource_server)
resource_server.destroy(assetId)
assert not resource_server.isCreated(assetId)

assert asset_server.openAssetById(assetId, resource_server)
reloaded = resource_server.getById(assetId)
assert reloaded is not None
assert reloaded.typeName == "PhScriptResource"
assert reloaded.code == "print('persisted from python asset server')"

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "engine", "asset_server", "resource_server", "resource", "run_result",
    "reloaded", "_phantom_cleanup")
)PY",
                                            "python", context);

  resourceServer->destroy(created->id);
  assetServer->unloadAsset(PhFilePath::toUtf8(assetPath));
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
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
                      "result = {'answer': __phantom_console_value, "
                      "'label': 'console'}\n"
                      "print(f'answer {__phantom_console_value}')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_EQ(entry.language, "python");
  auto value = entry.value.getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("answer").toInteger(), 42);
  EXPECT_EQ(value->at("label").toString(), "console");
  EXPECT_NE(entry.output.find("answer 42"), std::string::npos);
  EXPECT_TRUE(entry.error.empty());
  EXPECT_TRUE(entry.diagnostic.empty());

  PhConsoleEntry second = session->submit("print(__phantom_console_value)");
  ASSERT_TRUE(second.success) << second.diagnostic;
  EXPECT_FALSE(second.value.isValid());
  EXPECT_NE(second.output.find("42"), std::string::npos);

  PhConsoleEntry contextual =
      session->submitWithContext("result = value + 1\nprint(label)", [&] {
        PhScriptContext context;
        context.setValue("value", int64_t(10));
        context.setValue("label", "contextual");
        return context;
      }());
  ASSERT_TRUE(contextual.success) << contextual.diagnostic;
  EXPECT_EQ(contextual.value.toInteger(), 11);
  EXPECT_NE(contextual.output.find("contextual"), std::string::npos);

  PhConsoleEntry cleanup = session->submit("assert 'value' not in globals()\n"
                                           "assert 'label' not in globals()\n");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
  EXPECT_EQ(session->entries().size(), 4u);

  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ConsoleSessionCompletesPythonSymbols) {
  auto *consoleServer = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  ASSERT_NE(consoleServer, nullptr);

  const std::string sessionId = "phantom-python-completion-test";
  consoleServer->closeSession(sessionId);
  auto session = consoleServer->createSession(sessionId);
  ASSERT_TRUE(session);
  session->setLanguage("python");

  const std::string code = "PhEngine.PhConsoleSession.";
  PhScriptCompletionResult completions =
      session->complete(code, static_cast<int64_t>(code.size()));

  ASSERT_TRUE(completions.success) << completions.diagnostic;
  EXPECT_FALSE(completions.items.empty());
  EXPECT_TRUE(std::any_of(completions.items.begin(), completions.items.end(),
                          [](const PhScriptCompletion &item) {
                            return item.text.find("submit") !=
                                   std::string::npos;
                          }));
  auto submitCompletion =
      std::find_if(completions.items.begin(), completions.items.end(),
                   [](const PhScriptCompletion &item) {
                     return item.text.find("submit") != std::string::npos;
                   });
  ASSERT_NE(submitCompletion, completions.items.end());
  EXPECT_NE(submitCompletion->detail.find("submit("), std::string::npos);
  EXPECT_NE(submitCompletion->detail.find("code"), std::string::npos);
  EXPECT_TRUE(std::all_of(completions.items.begin(), completions.items.end(),
                          [&code](const PhScriptCompletion &item) {
                            return item.replacementStart == 0 &&
                                   item.replacementEnd ==
                                       static_cast<int64_t>(code.size());
                          }));

  const std::string moduleCode = "PhEngine.";
  PhScriptCompletionResult moduleCompletions =
      session->complete(moduleCode, static_cast<int64_t>(moduleCode.size()));
  ASSERT_TRUE(moduleCompletions.success) << moduleCompletions.diagnostic;
  auto typeCompletion = std::find_if(
      moduleCompletions.items.begin(), moduleCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("PhEngine.PhConsoleSession") != std::string::npos;
      });
  ASSERT_NE(typeCompletion, moduleCompletions.items.end());
  EXPECT_EQ(typeCompletion->kind, "type");

  auto functionCompletion = std::find_if(
      moduleCompletions.items.begin(), moduleCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("PhEngine.describe_type") != std::string::npos;
      });
  ASSERT_NE(functionCompletion, moduleCompletions.items.end());
  EXPECT_EQ(functionCompletion->kind, "function");

  PhConsoleEntry setup =
      session->submit("import PhEngine\nsession = PhEngine.PhConsoleSession()");
  ASSERT_TRUE(setup.success) << setup.diagnostic;

  const std::string instanceCode = "session.";
  PhScriptCompletionResult instanceCompletions = session->complete(
      instanceCode, static_cast<int64_t>(instanceCode.size()));
  ASSERT_TRUE(instanceCompletions.success) << instanceCompletions.diagnostic;
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.submit") != std::string::npos;
      }));
  auto instanceSubmitCompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.submit") != std::string::npos;
      });
  ASSERT_NE(instanceSubmitCompletion, instanceCompletions.items.end());
  EXPECT_EQ(instanceSubmitCompletion->kind, "method");
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.language") != std::string::npos;
      }));
  auto languageCompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.language") != std::string::npos;
      });
  ASSERT_NE(languageCompletion, instanceCompletions.items.end());
  EXPECT_EQ(languageCompletion->kind, "property");
  EXPECT_NE(languageCompletion->detail.find("language:"), std::string::npos);
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.isA") != std::string::npos;
      }));
  auto isACompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.isA") != std::string::npos;
      });
  ASSERT_NE(isACompletion, instanceCompletions.items.end());
  EXPECT_EQ(isACompletion->kind, "method");
  EXPECT_NE(isACompletion->detail.find("isA("), std::string::npos);

  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ReflectedConsoleCompletionIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

console = PhEngine.PhConsoleSession()
code = "PhEngine.PhConsoleSession."
result = console.complete(code, len(code))
assert result.success
texts = [item.text for item in result.items]
assert any("submit" in text for text in texts)
submit = next(item for item in result.items if "submit" in item.text)
assert "submit(" in submit.detail
assert "code" in submit.detail
assert result.items[0].replacementStart == 0
assert result.items[0].replacementEnd == len(code)

module_code = "PhEngine."
module_result = console.complete(module_code, len(module_code))
assert module_result.success
type_item = next(item for item in module_result.items if "PhEngine.PhConsoleSession" in item.text)
assert type_item.kind == "type"
function_item = next(item for item in module_result.items if "PhEngine.describe_type" in item.text)
assert function_item.kind == "function"

console.submit("import PhEngine\nsession = PhEngine.PhConsoleSession()")
instance_code = "session."
instance_result = console.complete(instance_code, len(instance_code))
assert instance_result.success
language = next(item for item in instance_result.items if "session.language" in item.text)
assert language.kind == "property"
assert "language:" in language.detail
is_a = next(item for item in instance_result.items if "session.isA" in item.text)
assert is_a.kind == "method"
assert "isA(" in is_a.detail
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ScriptResourceIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

script = PhEngine.PhScriptResource()
assert script.language == "python"
assert script.empty
script.code = "print('resource run')"
assert not script.empty
assert script.size == len(script.code)

run_result = script.run()
assert run_result.success, run_result.diagnostic
assert "resource run" in run_result.output

context = PhEngine.PhScriptContext()
context.setValue("value", 7)
assert context.size == 1
assert context.names() == ["value"]
script.code = "print(value + 5)"
context_result = script.runWithContext(context)
assert context_result.success, context_result.diagnostic
assert "12" in context_result.output
assert context.removeValue("value")
assert context.empty

script.code = "result = value + 8"
dict_context_result = script.runWithContext({"value": 9})
assert dict_context_result.success, dict_context_result.diagnostic
assert dict_context_result.value == 17, dict_context_result.value

completion_code = "script."
script.code = completion_code
completion = script.complete(len(completion_code))
assert completion.success, completion.diagnostic
run_item = next(item for item in completion.items if item.display == "run()")
assert run_item.kind == "method"
assert "run(" in run_item.detail
code_item = next(item for item in completion.items if item.display == "code")
assert code_item.kind == "property"
assert "code:" in code_item.detail

desc = PhEngine.describe_object(script)
properties = {item["name"] for item in desc["allProperties"]}
methods = {item["name"] for item in desc["allMethods"]}
assert "code" in properties
assert "language" in properties
assert "runWithContext" in methods
assert "complete" in methods

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "script", "run_result", "context", "context_result", "completion_code",
    "completion", "run_item", "code_item", "desc", "properties", "methods",
    "_phantom_cleanup")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, TextResourceIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

text = PhEngine.PhTextResource()
assert text.empty
assert text.lineCount == 0
text.text = "hello\npython"
assert not text.empty
assert text.size == len(text.text)
assert text.lineCount == 2
assert text.isA("PhTextResource")

desc = PhEngine.describe_object(text)
properties = {item["name"] for item in desc["allProperties"]}
methods = {item["name"] for item in desc["allMethods"]}
assert "text" in properties
assert "lineCount" in properties
assert "sourcePath" in properties
assert "saveSource" in methods

asset_server = PhEngine.PhEngine().getSubsystem("PhAssetServer")
assert "PhTextResource" in asset_server.availableAssetTypes()

resource_server = PhEngine.PhEngine().getSubsystem("PhResourceServer")
resource_server.destroy("python-reflected-text-resource")
created = resource_server.create("PhTextResource", "python-reflected-text-resource")
assert created is not None
assert created.typeName == "PhTextResource"
created.text = "from resource server"
assert created.lineCount == 1
assert resource_server.getById("python-reflected-text-resource").text == "from resource server"
assert resource_server.create("__MissingResourceType", "missing") is None
resource_server.destroy("python-reflected-text-resource")

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "text", "desc", "properties", "methods", "asset_server",
    "resource_server", "created", "_phantom_cleanup")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, ReflectedMethodFailureRaisesDiagnostic) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

console = PhEngine.PhConsoleSession()
console.language = "python"
assert console.language == "python"

entry = console.submit("print('bound method ok')")
assert entry.success
assert "bound method ok" in entry.output
value_entry = console.submit("result = {'x': 5, 'label': 'ok'}")
assert value_entry.success
assert value_entry.value["x"] == 5, value_entry.value
assert value_entry.value["label"] == "ok", value_entry.value
context_entry = console.submitWithContext("result = value * 2", {"value": 4})
assert context_entry.success, context_entry.diagnostic
assert context_entry.value == 8, context_entry.value

try:
    console.submit()
    raise AssertionError("expected argument count failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "expects" in msg

try:
    console.submit(123)
    raise AssertionError("expected type mismatch failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "type mismatch" in msg

try:
    console.language = 123
    raise AssertionError("expected property type mismatch")
except RuntimeError as e:
    msg = str(e)
    assert "language" in msg
    assert "type mismatch" in msg

try:
    PhEngine.PhConsoleSession(123)
    raise AssertionError("expected constructor failure")
except RuntimeError as e:
    msg = str(e)
    assert "PhConsoleSession" in msg
    assert "constructor" in msg
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_TRUE(result.error.empty());
}

TEST_F(PhantomPythonTest, ScriptNodeRunsPython) {
  PhScriptNode node;
  node.setLanguage("python");
  node.setScript(R"PY(
assert self.id == node.id, "self/node"
assert node.typeName == "PhScriptNode", node.typeName
assert node.name == "Script", node.name
assert input_trigger == "go", repr(input_trigger)
assert inputNames[:3] == ["trigger", "code", "language"], repr(inputNames)
assert inputValues[0] == "go", repr(inputValues)
assert len(inputValues) >= 3, repr(inputValues)
assert len(inputRevisions) >= 3, repr(inputRevisions)
result = inputValues[0] + "-value"
print('hello from script node')
)PY");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  auto outs = node.getOutputs();
  ASSERT_GT(outs.size(), 5u);
  EXPECT_TRUE(outs[1]->value().toBool()) << outs[4]->value().toString();
  EXPECT_EQ(outs[2]->value().toString(), "go-value");
  EXPECT_NE(outs[3]->value().toString().find("hello from script node"),
            std::string::npos)
      << outs[4]->value().toString();
  EXPECT_TRUE(outs[4]->value().toString().empty());
  EXPECT_TRUE(outs[5]->value().toString().empty())
      << outs[5]->value().toString();

  node.stop();
}

TEST_F(PhantomPythonTest, ScriptNodePublishesPythonCollectionResult) {
  PhScriptNode node;
  node.setLanguage("python");
  node.setScript(R"PY(
result = {
    "trigger": input_trigger,
    "items": [1, "two", 3.5],
    "tuple": ("x", 2),
}
)PY");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  auto outs = node.getOutputs();
  ASSERT_GT(outs.size(), 5u);
  EXPECT_TRUE(outs[1]->value().toBool()) << outs[5]->value().toString();

  auto value = outs[2]->value().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("trigger").toString(), "go");

  auto items = value->at("items").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(items);
  ASSERT_EQ(items->size(), 3u);
  EXPECT_EQ((*items)[0].toInteger(), 1);
  EXPECT_EQ((*items)[1].toString(), "two");
  EXPECT_DOUBLE_EQ((*items)[2].toReal(), 3.5);

  auto tuple = value->at("tuple").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(tuple);
  ASSERT_EQ(tuple->size(), 2u);
  EXPECT_EQ((*tuple)[0].toString(), "x");
  EXPECT_EQ((*tuple)[1].toInteger(), 2);

  node.stop();
}

TEST_F(PhantomPythonTest, RunStringWithContextExposesPythonGlobals) {
  PhScriptContext context;
  context.setValue("answer", int64_t(42));
  context.setValue("label", "ctx");
  context.setValue("context", "reserved-context");
  context.setValue("result", "reserved-result");

  PhScriptResult result = scriptingServer->runStringWithContext(
      R"PY(
assert context["answer"] == 42
assert context["context"] == "reserved-context"
assert context["result"] == "reserved-result"
assert result != "reserved-result"
assert answer == 42
result = answer + 1
print(label)
)PY",
      "python", context);

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInteger(), 43);
  EXPECT_NE(result.output.find("ctx"), std::string::npos);
  EXPECT_TRUE(result.error.empty());

  PhScriptResult cleanup =
      scriptingServer->runString("assert 'answer' not in globals()\n"
                                 "assert 'context' not in globals()\n",
                                 "python");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
}

TEST_F(PhantomPythonTest, RunStringReturnsPythonCollectionResult) {
  PhScriptResult typed =
      scriptingServer->runString("result = [1, 2, 3]\n", "python");
  ASSERT_TRUE(typed.success) << typed.diagnostic;
  auto typedValues = typed.value.getAs<std::vector<int>>();
  ASSERT_TRUE(typedValues);
  ASSERT_EQ(typedValues->size(), 3u);
  EXPECT_EQ((*typedValues)[0], 1);
  EXPECT_EQ((*typedValues)[2], 3);

  PhScriptResult mixed = scriptingServer->runString(
      R"PY(
result = [1, "two", 3.5, None, {"nested": ("x", 2)}]
)PY",
      "python");
  ASSERT_TRUE(mixed.success) << mixed.diagnostic;

  auto values = mixed.value.getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(values);
  ASSERT_EQ(values->size(), 5u);
  EXPECT_EQ((*values)[0].toInteger(), 1);
  EXPECT_EQ((*values)[1].toString(), "two");
  EXPECT_DOUBLE_EQ((*values)[2].toReal(), 3.5);
  EXPECT_TRUE((*values)[3].isNull());

  auto nested = (*values)[4].getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(nested);
  auto nestedTuple = nested->at("nested").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(nestedTuple);
  ASSERT_EQ(nestedTuple->size(), 2u);
  EXPECT_EQ((*nestedTuple)[0].toString(), "x");
  EXPECT_EQ((*nestedTuple)[1].toInteger(), 2);
}

TEST_F(PhantomPythonTest, ScriptComponentReceivesBorrowedSelf) {
  PhScriptComponent2d component;
  component.setName("Before Python");
  component.setRunOnStart(false);
  component.setLanguage("python");
  component.setScript(R"PY(
assert self.name == "Before Python"
assert context["self"] is self
self.name = "Updated By Python"
result = {"name": self.name, "kind": componentType}
print(self.name)
)PY");

  ASSERT_TRUE(component.execute()) << component.lastDiagnostic();
  EXPECT_EQ(component.getName(), "Updated By Python");
  auto value = component.lastValue().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("name").toString(), "Updated By Python");
  EXPECT_EQ(value->at("kind").toString(), "PhScriptComponent2d");
  EXPECT_NE(component.lastOutput().find("Updated By Python"),
            std::string::npos);

  PhScriptResult cleanup =
      scriptingServer->runString("assert 'self' not in globals()\n"
                                 "assert 'context' not in globals()\n",
                                 "python");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
}

TEST_F(PhantomPythonTest, ScriptComponentCanAccessOwningNode) {
  PhNode2d node;
  node.setName("Node Before Python");

  auto component = std::make_shared<PhScriptComponent2d>();
  component->setRunOnStart(false);
  component->setLanguage("python");
  component->setScript(R"PY(
assert node.id == self.node.id
assert nodeId == node.id
assert nodeName == node.name
if node is None:
    raise RuntimeError("expected owning node")
if node.name != "Node Before Python":
    raise RuntimeError("unexpected node name")
node.name = "Node Updated By Python"
print(node.name)
)PY");
  node.addComponent(component);
  ASSERT_EQ(component->getNode(), &node);

  ASSERT_TRUE(component->execute()) << component->lastDiagnostic();
  EXPECT_EQ(node.getName(), "Node Updated By Python");
  EXPECT_NE(component->lastOutput().find("Node Updated By Python"),
            std::string::npos);
}

TEST_F(PhantomPythonTest, ScriptComponentCanTraverseNodeHierarchy) {
  PhNode2d root;
  root.setName("Root");
  PhNode2d child;
  child.setName("Child");
  PhNode2d grandchild;
  grandchild.setName("Grandchild");
  root.addChild(&child);
  child.addChild(&grandchild);

  auto component = std::make_shared<PhScriptComponent2d>();
  component->setName("Hierarchy Script");
  component->setRunOnStart(false);
  component->setLanguage("python");
  component->setScript(R"PY(
def check(value, label):
    assert value, label

node = self.node
check(self.getNode().name == node.name, "self.getNode")
parent = node.parent
children = parent.children
components = node.components
check(node.typeName == "PhNode2d", "node.typeName")
check("PhNode2d" in repr(node), "node repr type")
check("borrowed" in repr(node), "node repr borrowed")
check(str(node) == repr(node), "node str repr")
node_dir = dir(node)
check("parent" in node_dir, "node dir parent")
check("findComponent" in node_dir, "node dir findComponent")
check("isA" in node_dir, "node dir isA")
check(node.isA("PhNode2d"), "node.isA PhNode2d")
check(node.isA("PhSceneObject"), "node.isA PhSceneObject")
check(node.isA("PhObject"), "node.isA PhObject")
check(not node.isA("PhComponent2d"), "node.isA not PhComponent2d")
check(not node.isA("MissingType"), "node.isA not MissingType")
check(node.hasProperty("name"), "node.hasProperty name")
check(node.hasProperty("typeName"), "node.hasProperty typeName")
check(node.hasProperty("parent"), "node.hasProperty parent")
check(not node.hasProperty("missingProperty"), "node.hasProperty missing")
check("name" in node.propertyNames, "node.propertyNames name")
check("typeName" in node.propertyNames, "node.propertyNames typeName")
check("parent" in node.propertyNames, "node.propertyNames parent")
check(node.hasMethod("isA"), "node.hasMethod isA")
check(node.hasMethod("findComponent"), "node.hasMethod findComponent")
check(not node.hasMethod("missingMethod"), "node.hasMethod missing")
check("isA" in node.methodNames, "node.methodNames isA")
check("findComponent" in node.methodNames, "node.methodNames findComponent")
check(node.getPropertyTypeName("parent") == "PhNode2d", "node.propertyType parent")
check(parent.getMethodParameterNames("findChild") == ["name", "recursive"], "method parameters findChild")
find_child_parameter_types = parent.getMethodParameterTypeNames("findChild")
check(len(find_child_parameter_types) == 2, "method parameter type count findChild")
check(all(len(t) > 0 for t in find_child_parameter_types), "method parameter type names findChild")
check(len(parent.getMethodReturnTypeName("findChild")) > 0, "method return findChild")
check(node.getProperty("name") == "Child", "node.getProperty name=" + repr(node.getProperty("name")))
node.setProperty("tag", "dynamic-tag")
check(node.tag == "dynamic-tag", "node.tag setProperty")
check(node.getProperty("tag") == "dynamic-tag", "node.getProperty tag")
check(parent.invoke("getChildCount") == 1, "invoke getChildCount")
check(parent.invoke("findChild", ["Grandchild", True]).name == "Grandchild", "invoke findChild")
check(node.invoke("setProperty", ["tag", "invoke-tag"]) == True, "invoke setProperty")
check(node.tag == "invoke-tag", "node.tag invoke setProperty")
check(node.invoke("getProperty", ["tag"]) == "invoke-tag", "invoke getProperty")
try:
    node.getProperty("missingProperty")
    raise AssertionError("expected missing property failure")
except RuntimeError as e:
    assert "missingProperty" in str(e)
assert parent.name == "Root"
assert parent.typeName == "PhNode2d"
assert parent.getChildCount() == 1
assert parent.childCount == 1
assert parent.getChildren()[0].name == "Child"
assert parent.getChild(0).name == "Child"
assert parent.findChild("Child").name == "Child"
assert parent.findChild("Grandchild") is None
grandchild_node = parent.findChild("Grandchild", True)
assert grandchild_node.name == "Grandchild"
assert len(children) == 1
assert children[0].name == "Child"
assert len(components) == 1
assert node.getComponentCount() == 1
assert node.componentCount == 1
assert node.getAllComponents()[0].name == "Hierarchy Script"
assert components[0].name == "Hierarchy Script"
assert node.getComponentShared(0).name == "Hierarchy Script"
assert node.getComponentShared(1) is None
script_component = node.findComponent("PhScriptComponent2d")
assert script_component.name == "Hierarchy Script"
assert script_component.typeName == "PhScriptComponent2d"
assert script_component.isA("PhScriptComponent2d")
assert script_component.isA("PhComponent2d")
assert script_component.isA("PhSceneObject")
assert script_component.isA("PhObject")
assert not script_component.isA("PhNode2d")
assert script_component.hasProperty("runOnStart")
assert script_component.hasProperty("node")
assert "runOnStart" in script_component.propertyNames
assert "node" in script_component.propertyNames
assert script_component.hasMethod("execute")
assert script_component.hasMethod("isA")
assert "execute" in dir(script_component)
assert "node" in dir(script_component)
assert "isA" in dir(script_component)
assert "execute" in script_component.methodNames
assert script_component.getPropertyTypeName("node") == "PhNode2d"
assert script_component.getMethodParameterNames("setProperty") == ["name", "value"]
node_description = PhEngine.describe_object(node)
assert node_description["name"] == "PhNode2d"
node_description_properties = {p["name"] for p in node_description["properties"]}
assert "parent" in node_description_properties
node_all_properties = {p["name"]: p for p in node_description["allProperties"]}
assert "parent" in node_all_properties
assert "id" in node_all_properties
assert node_all_properties["id"]["declaringType"] == "PhObject"
node_all_methods = {m["name"]: m for m in node_description["allMethods"]}
assert "findComponent" in node_all_methods
assert "isA" in node_all_methods
assert node_all_methods["isA"]["declaringType"] == "PhObject"
assert PhEngine.describe_property(node, "parent")["type"] == "PhNode2d"
assert PhEngine.describe_method(script_component, "execute")["name"] == "execute"
assert script_component.getProperty("runOnStart") == False
script_component.setProperty("runOnUpdate", True)
assert script_component.runOnUpdate == True
assert script_component.runOnStart == False
assert node.findComponent("PhComponent2d").name == "Hierarchy Script"
assert node.findComponent("MissingComponent") is None
matches = node.findComponents("PhComponent2d")
assert len(matches) == 1
assert matches[0].name == "Hierarchy Script"
assert parent.findComponentInChildren("PhScriptComponent2d").name == "Hierarchy Script"
assert grandchild_node.findComponentInParent("PhScriptComponent2d").name == "Hierarchy Script"
assert parent.findComponentInParent("PhScriptComponent2d") is None
print(parent.name + "/" + children[0].name + "/" + components[0].name)
)PY");
  child.addComponent(component);

  ASSERT_TRUE(component->execute()) << component->lastDiagnostic();
  EXPECT_NE(component->lastOutput().find("Root/Child/Hierarchy Script"),
            std::string::npos);
}

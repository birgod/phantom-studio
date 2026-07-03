#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhEngine.hpp>
#include <PhNode2d.hpp>
#include <PhScriptComponent2d.hpp>
#include <PhScriptNode.hpp>
#include <chrono>
#include <gtest/gtest.h>
#include <memory>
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

TEST_F(PhantomPythonTest, ReflectionIntrospection) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhEngine

types = PhEngine.list_types()
assert "PhConsoleSession" in types
assert PhEngine.has_type("PhConsoleSession")
assert not PhEngine.has_type("__missing_type__")

desc = PhEngine.describe_type("PhConsoleSession")
assert desc["name"] == "PhConsoleSession"
assert desc["singleton"] is False
assert len(desc["constructors"]) >= 1

properties = {p["name"]: p for p in desc["properties"]}
assert "language" in properties
assert properties["entries"]["readOnly"] is True

methods = {m["name"]: m for m in desc["methods"]}
assert "submit" in methods
assert methods["submit"]["static"] is False
assert len(methods["submit"]["parameters"]) == 1

try:
    PhEngine.describe_type("__missing_type__")
    raise AssertionError("expected unknown type failure")
except RuntimeError as e:
    assert "__missing_type__" in str(e)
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
  EXPECT_TRUE(std::all_of(completions.items.begin(), completions.items.end(),
                          [&code](const PhScriptCompletion &item) {
                            return item.replacementStart == 0 &&
                                   item.replacementEnd ==
                                       static_cast<int64_t>(code.size());
                          }));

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
assert result.items[0].replacementStart == 0
assert result.items[0].replacementEnd == len(code)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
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

TEST_F(PhantomPythonTest, RunStringWithContextExposesPythonGlobals) {
  PhScriptContext context;
  context.setValue("answer", int64_t(42));
  context.setValue("label", "ctx");

  PhScriptResult result = scriptingServer->runStringWithContext(
      R"PY(
assert context["answer"] == 42
assert answer == 42
print(label)
)PY",
      "python", context);

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_NE(result.output.find("ctx"), std::string::npos);
  EXPECT_TRUE(result.error.empty());

  PhScriptResult cleanup =
      scriptingServer->runString("assert 'answer' not in globals()\n"
                                 "assert 'context' not in globals()\n",
                                 "python");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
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
print(self.name)
)PY");

  ASSERT_TRUE(component.execute()) << component.lastDiagnostic();
  EXPECT_EQ(component.getName(), "Updated By Python");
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
node = self.getNode()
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
assert "execute" in script_component.methodNames
assert script_component.getPropertyTypeName("node") == "PhNode2d"
assert script_component.getMethodParameterNames("setProperty") == ["name", "value"]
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

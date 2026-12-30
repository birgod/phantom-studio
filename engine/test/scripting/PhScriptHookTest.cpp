#include <PhEngine.hpp>
#include <core/PhNode.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptSource.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhFakeScriptLanguage.hpp"
#include "PhTestScripts.hpp"

#include <memory>
#include <string>

#include <gtest/gtest.h>

// A script overriding an engine virtual, on an object of an ordinary type.
//
// Scripts used to need a class written for them in C++ -- one that overrode the
// virtual and forwarded it. That was a class per kind of object, so only the
// three kinds someone had written could be scripted at all, and only the
// handful of methods each one remembered to forward.
//
// Here the engine's own virtual asks whether the object's script implements the
// hook. Nothing was written for the type in question -- it is a plain
// PhComponent3d -- and the script still runs.
namespace {

class PhScriptHookTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    if (server)
      server->unregisterLanguage(language->name());
    language.reset();
  }

  // A class the fake language defines, extending `base`.
  void declare(const std::string &name, const std::string &base,
               const std::string &members = "method onUpdate\n") {
    PhScriptModuleSource source;
    source.id = "hooks/" + name;
    source.code = "class " + name + " : " + base + "\n" + members;
    ASSERT_TRUE(server->domain("fake")->loadModule(source).success);
  }

  PhScriptingServer *server = nullptr;
  std::shared_ptr<FakeLanguage> language;
};

// Looks at another object's script as it starts itself, then switches off the
// node it is on.
class SwitchingComponent : public PhComponent3d {
public:
  PhComponent3d *other = nullptr;
  bool sawItRunning = false;

  void onStart() override {
    sawItRunning = PhScriptHost::ensure(*other).scriptInstance() != nullptr;
    other->node()->setEnabled(false);
  }
};

TEST_F(PhScriptHookTest, ExtensionPointsAreDeclaredWhereTheyBelong) {
  const auto hooksOf = [](const char *typeName) {
    std::set<std::string> names;
    PhTypeInfo *type = PhTypeRegistry::findType(typeName);
    EXPECT_NE(type, nullptr) << typeName;
    if (type)
      for (const PhScriptHookInfo &hook : type->scriptHooks())
        names.insert(hook.signature.name());
    return names;
  };

  // The lifecycle belongs to SceneObject, so declaring it once is what makes
  // every node, component and graph node scriptable.
  const std::set<std::string> lifecycle = hooksOf("Node");
  EXPECT_TRUE(lifecycle.contains("onStart"));
  EXPECT_TRUE(lifecycle.contains("onUpdate"));
  EXPECT_TRUE(lifecycle.contains("onStop"));

  // What a graph node adds is its own.
  EXPECT_TRUE(hooksOf("GraphNode").contains("process"));

  // And a type that declares none says so rather than reporting its bases'.
  // Emitting an inherited hook again is what hides the base's virtual.
  EXPECT_TRUE(hooksOf("Node3d").empty());
  EXPECT_TRUE(hooksOf("MeshComponent3d").empty());
  // One that adds some lists those alone.
  EXPECT_TRUE(hooksOf("Component3d").contains("onPointerDown"));
  EXPECT_FALSE(hooksOf("Component3d").contains("onUpdate"));
  EXPECT_TRUE(hooksOf("LayerComponent").contains("onPointerDown"));

  // The set a script extending one of them may implement is the whole chain.
  std::set<std::string> available;
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor("GraphNode"))
    available.insert(hook.signature.name());
  EXPECT_TRUE(available.contains("process"));
  EXPECT_TRUE(available.contains("onUpdate"))
      << "a graph node script cannot implement the lifecycle";
}

// A hook is the method it was declared on, not a copy of it.
//
// `.virtualMethod("onUpdate", ...).params({"deltaTime"})` names the parameter
// after the hook has been recorded. A hook that took its own copy of the
// signature kept the unnamed one, and every new script arrived with
// `OnUpdate(double arg0)` in it -- the templates read the hook, and the hook is
// where the name was missing.
TEST_F(PhScriptHookTest, AHookCarriesTheParameterNamesItWasDeclaredWith) {
  for (const PhScriptHookInfo &hook : PhScriptType::hooksFor("Component3d")) {
    if (hook.signature.name() != "onUpdate")
      continue;
    ASSERT_EQ(hook.signature.parameters().size(), 1u);
    EXPECT_EQ(hook.signature.parameters().front().name(), "deltaTime");
    return;
  }
  FAIL()
      << "onUpdate is not among the hooks a Component3d script may implement";
}

TEST_F(PhScriptHookTest, AnObjectRunsAScriptWithNoHostClass) {
  declare("Spinner", "Component3d");

  auto node = std::make_unique<PhComponent3d>();
  // What "attaching a script" is now: the object holds a host, and nothing
  // about PhComponent3d had to be written for this.
  PhScriptHost &host = PhScriptHost::ensure(*node);
  host.setScriptAsset(phTestScriptRef(
      "class Spinner : Component3d\nmethod onUpdate\n", "fake"));
  host.setScriptClass("Spinner");
  ASSERT_TRUE(host.attachScript()) << host.scriptDiagnostic();

  // The object now reports the script's type as its own, all the way from
  // PhObject.
  EXPECT_EQ(node->typeName(), "Spinner");

  // The engine's own virtual is the call site.
  node->loadNode();
  node->startNode();
  node->updateNode(0.25);

  auto *instance = static_cast<FakeInstance *>(host.scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(instance->callCounts["onUpdate"], 1)
      << "PhNode::onUpdate did not reach the script";
  EXPECT_DOUBLE_EQ(instance->lastDelta, 0.25);
}

// A script on the node itself, not on one of its components. Catches a node
// driving its components and children without taking its own turn: a script
// on the node then never ticks, and its content is never made current.
TEST_F(PhScriptHookTest, AScriptOnANodeReceivesTheLifecycle) {
  declare("NodeSpinner", "Node3d", "method onUpdate\nmethod onUpdateContent\n");

  auto node = std::make_unique<PhNode3d>();
  PhScriptHost &host = PhScriptHost::ensure(*node);
  host.setScriptAsset(phTestScriptRef(
      "class NodeSpinner : Node3d\nmethod onUpdate\nmethod onUpdateContent\n",
      "fake"));
  host.setScriptClass("NodeSpinner");
  ASSERT_TRUE(host.attachScript()) << host.scriptDiagnostic();

  node->loadNode();
  node->startNode();
  node->updateNode(0.5);
  node->updateNodeContent();

  auto *instance = static_cast<FakeInstance *>(host.scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(instance->callCounts["onUpdate"], 1)
      << "updateNode() skipped the node's own onUpdate";
  EXPECT_DOUBLE_EQ(instance->lastDelta, 0.5);
  EXPECT_EQ(instance->callCounts["onUpdateContent"], 1)
      << "updateNodeContent() skipped the node's own onUpdateContent";
}

// Every script of what starts together is built before the first onStart, so
// one may reach for another there. One switched off before its own turn has run
// nothing but its constructor, and is let go of all the same.
TEST_F(PhScriptHookTest, ScriptsAreRunningBeforeTheFirstOneStarts) {
  PhScene3d scene;
  auto switching = std::make_shared<SwitchingComponent>();
  scene.rootNode()->createChild("First")->addComponent(switching);
  auto *scripted = dynamic_cast<PhComponent3d *>(
      scene.rootNode()->createChild("Second")->createComponent("Component3d"));
  ASSERT_NE(scripted, nullptr);
  switching->other = scripted;
  PhScriptHost &host = PhScriptHost::ensure(*scripted);
  host.setScriptAsset(phTestScriptRef("class LateStarter : Component3d\n"
                                      "method onStart\n"
                                      "method onStop\n",
                                      "fake"));

  scene.rootNode()->startNode();
  EXPECT_TRUE(switching->sawItRunning) << "its script had not been built yet";
  EXPECT_FALSE(scripted->isStarted());
  auto *instance = static_cast<FakeInstance *>(host.scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_TRUE(instance->callCounts.empty());

  // Back on, it starts where it would have.
  scripted->node()->setEnabled(true);
  EXPECT_TRUE(scripted->isStarted());
  EXPECT_EQ(instance->callCounts["onStart"], 1);
  EXPECT_EQ(host.scriptInstance(), instance) << "and is not built again";
  scene.rootNode()->stopNode();

  scene.rootNode()->startNode();
  ASSERT_NE(host.scriptInstance(), nullptr);
  scene.rootNode()->stopNode();
  EXPECT_EQ(host.scriptInstance(), nullptr) << "left running";
}

// A scene steps only what does something, and a script makes that of a node
// that did nothing until then.
TEST_F(PhScriptHookTest, AScriptGivenWhileTheScenePlaysIsStepped) {
  PhScene3d scene;
  PhNode3d *node = scene.createNode("N");
  PhComponent *component = node->createComponent("Component3d");
  ASSERT_NE(component, nullptr);
  scene.start();
  scene.update(0.5);

  const auto give = [](PhObject &object, const std::string &source,
                       const std::string &name) -> PhScriptHost & {
    PhScriptHost &host = PhScriptHost::ensure(object);
    host.setScriptAsset(phTestScriptRef(source, "fake"));
    host.setScriptClass(name);
    EXPECT_TRUE(host.attachScript()) << host.scriptDiagnostic();
    return host;
  };
  const auto updates = [](PhScriptHost &host) {
    auto *instance = static_cast<FakeInstance *>(host.scriptInstance());
    return instance ? instance->callCounts["onUpdate"] : -1;
  };
  PhScriptHost &one =
      give(*node, "class StepNode : Node3d\nmethod onUpdate\n", "StepNode");
  scene.update(0.5);
  PhScriptHost &other = give(
      *component, "class StepOn : Component3d\nmethod onUpdate\n", "StepOn");
  scene.update(0.5);
  // It starts with the object, which is started already.
  node->stopNode();
  node->startNode();
  scene.update(0.5);
  EXPECT_EQ(updates(one), 1);
  EXPECT_EQ(updates(other), 1);
  scene.stop();
}

TEST_F(PhScriptHookTest, AnUnscriptedObjectIsUntouched) {
  // The branch every engine virtual now carries has to cost nothing and change
  // nothing for the objects that are not scripted, which is nearly all of them.
  auto node = std::make_unique<PhComponent3d>();
  EXPECT_EQ(PhScriptHost::find(*node), nullptr);
  EXPECT_EQ(node->typeName(), "Component3d");

  node->loadNode();
  node->startNode();
  node->updateNode(0.25);
  EXPECT_EQ(node->typeName(), "Component3d");
}

TEST_F(PhScriptHookTest, AHookTheScriptDoesNotImplementFallsThrough) {
  auto node = std::make_unique<PhComponent3d>();
  PhScriptHost &host = PhScriptHost::ensure(*node);
  // Declares onUpdate and nothing else.
  host.setScriptAsset(
      phTestScriptRef("class Quiet : Component3d\nmethod onUpdate\n", "fake"));
  host.setScriptClass("Quiet");
  ASSERT_TRUE(host.attachScript()) << host.scriptDiagnostic();

  node->loadNode();
  node->startNode();

  auto *instance = static_cast<FakeInstance *>(host.scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(instance->callCounts["onStart"], 0)
      << "a hook the script never declared was called anyway";
}

// The script slot is a property of every object, and an object nobody scripted
// must not carry it into the file. Five strings on everything was the reason
// for a class per kind of scriptable thing; one value that knows when it is
// unset is what replaces them.
TEST_F(PhScriptHookTest, AnUnscriptedObjectWritesNoScript) {
  PhTypeInfo *type = PhTypeRegistry::findType("Component3d");
  ASSERT_NE(type, nullptr);

  PhComponent3d plain;
  PhArchive bare = PhReflectionArchive::save(&plain, type);
  EXPECT_FALSE(bare.has("script"))
      << "an object with no script still wrote one:\n"
      << bare.dump(PhArchive::Format::TOML);

  PhComponent3d scripted;
  PhScriptHost &host = PhScriptHost::ensure(scripted);
  host.setScriptAsset(
      phTestScriptRef("class Kept : Component3d\nmethod onUpdate\n", "fake"));
  host.setScriptClass("Kept");

  PhArchive written = PhReflectionArchive::save(&scripted, type);
  ASSERT_TRUE(written.has("script")) << "the script was not written";
  EXPECT_EQ(written["script"]["className"].asString(), "Kept");
  EXPECT_TRUE(written["script"].has("asset"));

  // And it comes back as one value, not five loose fields.
  PhComponent3d restored;
  ASSERT_TRUE(PhReflectionArchive::load(&restored, type, written));
  ASSERT_NE(PhScriptHost::find(restored), nullptr);
  EXPECT_EQ(PhScriptHost::find(restored)->scriptClass(), "Kept");
}

} // namespace

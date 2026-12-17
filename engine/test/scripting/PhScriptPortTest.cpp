#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptSource.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhFakeScriptLanguage.hpp"

#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// The pins of a node a script class describes.
//
// A node kind written in C++ adds its ports in the constructor. A script class
// cannot: it is not a C++ class, and the object it runs in was built before the
// class was known. So the node grows the ports the class declared whenever the
// class is bound -- which is also when a reload changes them.
namespace {

class PhScriptPortTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    PhScriptType::undefine("Pins");
    if (server)
      server->unregisterLanguage(language->getName());
    language.reset();
  }

  // A node running a class with these members. Embedded, so the code travels
  // with the object and no asset has to exist.
  void bind(PhGraphNode &node, const std::string &members) {
    PhScriptHost &host = node.ensureScriptHost();
    host.setScriptMode(PhScriptSourceMode::Embedded);
    host.setScriptLanguage("fake");
    host.setScriptClass("Pins");
    host.setScriptCode("class Pins : GraphNode\nmethod process\n" + members);
    ASSERT_TRUE(node.reloadScript()) << host.scriptDiagnostic();
  }

  PhScriptingServer *server = nullptr;
  std::shared_ptr<FakeLanguage> language;
};

TEST_F(PhScriptPortTest, AClassDeclaresTheNodesPins) {
  PhGraphNode node;
  bind(node, "in value double\nout result double\nin go exec\nout done exec\n");

  ASSERT_EQ(node.getPortCount(), 4u);
  ASSERT_NE(node.findInput("value"), nullptr);
  ASSERT_NE(node.findOutput("result"), nullptr);

  // The declared type, said in the graph's own vocabulary: every width of
  // number is "number", and that is what decides whether a wire may be drawn.
  EXPECT_EQ(node.findInput("value")->dataType(), "number");
  EXPECT_TRUE(node.findInput("value")->isData());

  // An exec pin carries no value, so there is no type to derive.
  ASSERT_NE(node.findInput("go"), nullptr);
  EXPECT_TRUE(node.findInput("go")->isExec());
  EXPECT_EQ(node.findInput("go")->dataType(), "exec");
  EXPECT_TRUE(node.findOutput("done")->isExec());
}

// The values move around process(), so a script reads and writes its pins as
// plain members and the graph does the carrying.
TEST_F(PhScriptPortTest, ValuesArriveOnTheMembersAndLeaveOnThePins) {
  PhGraphNode node;
  bind(node, "in value double\nout result double\n");
  ASSERT_TRUE(node.ensureScriptHost().attachScript())
      << node.ensureScriptHost().scriptDiagnostic();
  auto *instance =
      static_cast<FakeInstance *>(node.ensureScriptHost().scriptInstance());
  ASSERT_NE(instance, nullptr);

  node.findInput("value")->setValue(2.5);
  // What a process() that ran would have left behind.
  instance->members["result"] = 7.0;
  node.process();

  EXPECT_DOUBLE_EQ(instance->get("value").toDouble(), 2.5);
  EXPECT_DOUBLE_EQ(node.findOutput("result")->value().toDouble(), 7.0);
  EXPECT_EQ(instance->callCounts["process"], 1);
}

// An unconnected input reads as what the class declared, not as nothing.
TEST_F(PhScriptPortTest, AnUnconnectedInputKeepsTheDeclaredValue) {
  PhGraphNode node;
  bind(node, "in value double 4.0\n");
  ASSERT_TRUE(node.ensureScriptHost().attachScript());
  auto *instance =
      static_cast<FakeInstance *>(node.ensureScriptHost().scriptInstance());

  node.process();
  EXPECT_DOUBLE_EQ(instance->get("value").toDouble(), 4.0);
}

// A reload keeps the pins that are still declared -- id included, because that
// is what a connection refers to. Renaming one member must not rewire the rest
// of the graph.
TEST_F(PhScriptPortTest, AReloadKeepsThePinsThatSurviveItAndTheirWires) {
  PhGraphScene scene;
  PhGraphNode *source = scene.graph().createNode("GraphNode");
  ASSERT_NE(source, nullptr);
  PhGraphPort *keptOut = source->addDataOutput("kept", "number");
  PhGraphPort *droppedOut = source->addDataOutput("dropped", "number");

  auto owned = std::make_shared<PhGraphNode>();
  PhGraphNode *node = scene.graph().addNode(owned);
  ASSERT_NE(node, nullptr);
  bind(*node, "in kept double\nin dropped double\n");

  ASSERT_NE(scene.graph().connect(keptOut, node->findInput("kept")), nullptr);
  ASSERT_NE(scene.graph().connect(droppedOut, node->findInput("dropped")),
            nullptr);
  ASSERT_EQ(scene.graph().getConnectionCount(), 2u);
  const std::string keptId = node->findInput("kept")->getId();

  // The same class, with one member gone and another added.
  node->ensureScriptHost().setScriptCode(
      "class Pins : GraphNode\nmethod process\nin kept double\n"
      "in added double\n");
  ASSERT_TRUE(node->reloadScript());

  EXPECT_EQ(node->findInput("kept")->getId(), keptId)
      << "the surviving pin was rebuilt, so its wire points at nothing";
  EXPECT_NE(node->findInput("added"), nullptr);
  EXPECT_EQ(node->findInput("dropped"), nullptr);

  // The wire to the pin that is gone goes with it, rather than being left
  // pointing at an id nothing answers to.
  EXPECT_EQ(scene.graph().getConnectionCount(), 1u);
  EXPECT_EQ(scene.graph().getConnections().front()->toPort(),
            node->findInput("kept"));
}

// An exec output a script declared has to be firable, or it is a pin that can
// never do anything. A C++ node kind writes a rising pulse on the pin by hand;
// this is that, named, so a script can say it too.
TEST_F(PhScriptPortTest, AnExecOutputCanBeFiredByName) {
  PhGraphNode node;
  bind(node, "out done exec\nout value double\n");

  const uint64_t before = node.findOutput("done")->revision();
  EXPECT_TRUE(node.trigger("done"));
  EXPECT_GT(node.findOutput("done")->revision(), before)
      << "the executor watches the revision, so a pulse that does not raise it "
         "reaches nothing";

  // A data pin is not an exec pin, and neither is a name nothing answers to.
  EXPECT_FALSE(node.trigger("value"));
  EXPECT_FALSE(node.trigger("nothing"));
}

// A class with an exec input is asking to be run when something pulses it --
// which is what every C++ node kind says in its constructor. Left on
// EveryFrame, the pin would be decoration: the node would run regardless.
TEST_F(PhScriptPortTest, AnExecInputMakesTheNodeRunOnDemand) {
  PhGraphNode node;
  bind(node, "in go exec\n");
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);

  // A policy the author chose is theirs, not something a reload overrules.
  node.setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  ASSERT_TRUE(node.reloadScript());
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::Manual);
}

// And a class with no exec input leaves the default alone: it has nothing to
// wait for, so it runs with the rest of the graph.
TEST_F(PhScriptPortTest, WithoutAnExecInputTheNodeKeepsRunningEveryFrame) {
  PhGraphNode node;
  bind(node, "in value double\n");
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::EveryFrame);
}

// A node whose class went missing keeps its pins.
//
// The class is gone but the node is not: its script asset was deleted, or its
// file stopped compiling. Taking the pins would take the wires, so undoing the
// delete would give back a node connected to nothing -- and a graph is mostly
// its connections.
TEST_F(PhScriptPortTest, AMissingScriptKeepsThePinsSoItCanComeBack) {
  PhGraphNode node;
  bind(node, "in value double\nout result double\n");
  ASSERT_EQ(node.getPortCount(), 2u);
  const std::string valueId = node.findInput("value")->getId();

  // What losing the class looks like: the object still says it should be
  // running a script, and has none.
  node.ensureScriptHost().detachScript();
  EXPECT_TRUE(node.ensureScriptHost().scriptMissing());
  EXPECT_EQ(node.getPortCount(), 2u) << "the wires went with the pins";

  // And the way back leaves the wires where they were, because the pins were
  // never rebuilt.
  ASSERT_TRUE(node.reloadScript());
  EXPECT_FALSE(node.ensureScriptHost().scriptMissing());
  ASSERT_NE(node.findInput("value"), nullptr);
  EXPECT_EQ(node.findInput("value")->getId(), valueId);
}

// Deleting the script asset a node runs. The node stayed in the graph with no
// pins, no name of its own and no way to tell why -- so it read as an ordinary
// empty node that could not be got rid of.
TEST_F(PhScriptPortTest, DeletingTheAssetLeavesAMarkedNodeAndItsWires) {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomMissingScriptTest";
  const auto assetsDir = root / "assets";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetsDir);
  PhFilePath::setAssetsRoot(assetsDir);

  const auto assetPath = assetsDir / "Pins.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource",
                                  PhFilePath::toUtf8(assetPath), ".fake"));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(script);
  script->setText("class Pins : GraphNode\nmethod process\nin value double\n");
  ASSERT_TRUE(script->saveSource());
  ASSERT_FALSE(server->classesOfScript(script).empty());

  PhGraphScene scene;
  PhGraphNode *source = scene.graph().createNode("GraphNode");
  ASSERT_NE(source, nullptr);
  PhGraphPort *out = source->addDataOutput("value", "number");

  auto owned = std::make_shared<PhGraphNode>();
  PhGraphNode *node = scene.graph().addNode(owned);
  ASSERT_NE(node, nullptr);
  node->ensureScriptHost().setScriptMode(PhScriptSourceMode::Asset);
  node->ensureScriptHost().setScriptAsset(PhRef<PhScriptResource>(script));
  ASSERT_TRUE(node->reloadScript())
      << node->ensureScriptHost().scriptDiagnostic();
  ASSERT_NE(node->findInput("value"), nullptr);
  ASSERT_NE(scene.graph().connect(out, node->findInput("value")), nullptr);
  const std::string pinId = node->findInput("value")->getId();

  // The asset goes.
  EXPECT_TRUE(server->forgetScriptAsset(script->getId()));

  // The node is still there, says what is wrong, and has kept everything the
  // graph was drawn with.
  EXPECT_TRUE(node->ensureScriptHost().scriptMissing());
  EXPECT_FALSE(node->ensureScriptHost().scriptDiagnostic().empty());
  EXPECT_EQ(node->getPortCount(), 1u);
  EXPECT_EQ(scene.graph().getConnectionCount(), 1u);
  EXPECT_EQ(node->findInput("value")->getId(), pinId);

  PhScriptType::undefine("Pins");
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// Removing the script is not the same as losing it: nothing is missing, and
// the pins were the class's to take.
TEST_F(PhScriptPortTest, RemovingTheScriptRemovesThePins) {
  PhGraphNode node;
  bind(node, "in value double\nout result double\n");
  ASSERT_EQ(node.getPortCount(), 2u);

  node.ensureScriptHost().setScriptSource({});
  node.ensureScriptHost().detachScript();
  EXPECT_FALSE(node.ensureScriptHost().scriptMissing());
  EXPECT_EQ(node.getPortCount(), 0u);
}

} // namespace

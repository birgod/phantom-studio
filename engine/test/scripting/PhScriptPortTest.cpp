#include "PhFakeScriptLanguage.hpp"

#include <PhEngine.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhScriptHost.hpp>
#include <PhScriptSource.hpp>
#include <PhScriptType.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <scripting/PhScriptingServer.hpp>

#include <memory>
#include <string>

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
    server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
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
  PhGraphNode *source = scene.createNode("GraphNode");
  ASSERT_NE(source, nullptr);
  PhGraphPort *keptOut = source->addDataOutput("kept", "number");
  PhGraphPort *droppedOut = source->addDataOutput("dropped", "number");

  auto owned = std::make_shared<PhGraphNode>();
  PhGraphNode *node = scene.addNode(owned);
  ASSERT_NE(node, nullptr);
  bind(*node, "in kept double\nin dropped double\n");

  ASSERT_NE(scene.connect(keptOut, node->findInput("kept")), nullptr);
  ASSERT_NE(scene.connect(droppedOut, node->findInput("dropped")), nullptr);
  ASSERT_EQ(scene.getConnectionCount(), 2u);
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
  EXPECT_EQ(scene.getConnectionCount(), 1u);
  EXPECT_EQ(scene.getConnections().front()->toPort(), node->findInput("kept"));
}

// Dropping the script takes its pins with it: they were the class's shape, not
// the node's.
TEST_F(PhScriptPortTest, LosingTheScriptLosesThePins) {
  PhGraphNode node;
  bind(node, "in value double\nout result double\n");
  ASSERT_EQ(node.getPortCount(), 2u);

  node.ensureScriptHost().detachScript();
  EXPECT_EQ(node.getPortCount(), 0u);
}

} // namespace

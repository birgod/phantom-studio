#include <PhAddGraphNodeCommand.hpp>
#include <PhArchive.hpp>
#include <PhCommandServer.hpp>
#include <PhConnectGraphCommand.hpp>
#include <PhDisconnectGraphCommand.hpp>
#include <PhGraphArchive.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

// ============================================================================
// Test node: records evaluation order into a shared sink.
// ============================================================================

class ProcessOrderNode : public PhGraphNode {
public:
  std::vector<int> *sink = nullptr;
  int tag = 0;
  void process() override {
    if (sink)
      sink->push_back(tag);
  }
};

// ============================================================================
// PhGraphNode / PhGraphPort
// ============================================================================

TEST(PhGraphNodeTest, AddPorts) {
  PhGraphNode node("Math");
  auto *a = node.addInput("a", "float");
  auto *b = node.addInput("b", "float");
  auto *out = node.addOutput("out", "float");

  EXPECT_EQ(node.getInputs().size(), 2u);
  EXPECT_EQ(node.getOutputs().size(), 1u);
  EXPECT_EQ(node.getAllPorts().size(), 3u);
  EXPECT_TRUE(a->isInput());
  EXPECT_TRUE(out->isOutput());
  EXPECT_EQ(b->dataType(), "float");
  EXPECT_EQ(node.findPort(a->getId()), a);
  EXPECT_EQ(a->getNode(), &node);
}

TEST(PhGraphNodeTest, RemovePort) {
  PhGraphNode node;
  auto *a = node.addInput("a");
  node.addOutput("out");
  node.removePort(a);
  EXPECT_EQ(node.getAllPorts().size(), 1u);
}

// ============================================================================
// PhGraphScene: nodes & connections
// ============================================================================

TEST(PhGraphSceneTest, AddRemoveNodes) {
  PhGraphScene scene;
  auto *n1 = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *n2 = scene.addNode(std::make_shared<PhGraphNode>("B"));
  EXPECT_EQ(scene.getNodeCount(), 2u);
  EXPECT_EQ(scene.findNode(n1->getId()), n1);

  scene.removeNode(n2);
  EXPECT_EQ(scene.getNodeCount(), 1u);
  EXPECT_EQ(scene.getNodes().front(), n1);
}

TEST(PhGraphSceneTest, ConnectValidation) {
  PhGraphScene scene;
  auto *a = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "float");
  auto *bout = b->addOutput("out", "float");

  // output -> input is valid
  EXPECT_TRUE(scene.canConnect(aout, bin));
  // input -> output is invalid (but connect() normalizes order)
  EXPECT_FALSE(scene.canConnect(bin, aout));
  // same node is invalid
  EXPECT_FALSE(scene.canConnect(bout, bin));

  auto *c = scene.connect(bin, aout); // reversed args, should normalize
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(c->fromPort(), aout);
  EXPECT_EQ(c->toPort(), bin);
  EXPECT_EQ(scene.getConnections().size(), 1u);
}

TEST(PhGraphSceneTest, TypeMismatchRejected) {
  PhGraphScene scene;
  auto *a = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "string");
  EXPECT_FALSE(scene.canConnect(aout, bin));
  EXPECT_EQ(scene.connect(aout, bin), nullptr);
}

TEST(PhGraphSceneTest, RemoveNodeDropsConnections) {
  PhGraphScene scene;
  auto *a = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.addNode(std::make_shared<PhGraphNode>("B"));
  scene.connect(a->addOutput("out"), b->addInput("in"));
  ASSERT_EQ(scene.getConnections().size(), 1u);
  scene.removeNode(a);
  EXPECT_EQ(scene.getConnections().size(), 0u);
}

TEST(PhGraphSceneTest, ProcessTopologicalOrder) {
  PhGraphScene scene;
  std::vector<int> order;

  auto make = [&](int tag) {
    auto node = std::make_shared<ProcessOrderNode>();
    node->sink = &order;
    node->tag = tag;
    node->addInput("in");
    node->addOutput("out");
    return scene.addNode(node);
  };

  // chain: 1 -> 2 -> 3
  auto *n1 = static_cast<ProcessOrderNode *>(make(1));
  auto *n2 = static_cast<ProcessOrderNode *>(make(2));
  auto *n3 = static_cast<ProcessOrderNode *>(make(3));
  scene.connect(n1->getOutputs()[0], n2->getInputs()[0]);
  scene.connect(n2->getOutputs()[0], n3->getInputs()[0]);

  scene.process();
  ASSERT_EQ(order.size(), 3u);
  // 1 before 2, 2 before 3
  EXPECT_LT(std::find(order.begin(), order.end(), 1),
            std::find(order.begin(), order.end(), 2));
  EXPECT_LT(std::find(order.begin(), order.end(), 2),
            std::find(order.begin(), order.end(), 3));
}

// ============================================================================
// Serialization round-trip
// ============================================================================

TEST(PhGraphArchiveTest, SceneRoundTrip) {
  PhGraphScene scene;
  auto *a = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.addNode(std::make_shared<PhGraphNode>("B"));
  a->setPosition({10.0f, 20.0f});
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "float");
  scene.connect(aout, bin);

  PhArchive archive = PhGraphArchive::saveScene(scene);

  PhGraphScene loaded;
  ASSERT_TRUE(PhGraphArchive::loadScene(loaded, archive));

  ASSERT_EQ(loaded.getNodeCount(), 2u);
  auto *la = loaded.findNode(a->getId());
  auto *lb = loaded.findNode(b->getId());
  ASSERT_NE(la, nullptr);
  ASSERT_NE(lb, nullptr);
  EXPECT_EQ(la->getName(), "A");
  EXPECT_FLOAT_EQ(la->position().x(), 10.0f);
  EXPECT_FLOAT_EQ(la->position().y(), 20.0f);

  ASSERT_EQ(loaded.getConnections().size(), 1u);
  auto *conn = loaded.getConnections().front();
  ASSERT_TRUE(conn->isValid());
  EXPECT_EQ(conn->fromPort()->getNode(), la);
  EXPECT_EQ(conn->toPort()->getNode(), lb);
}

// ============================================================================
// Commands + Undo/Redo
// ============================================================================

TEST(PhGraphCommandTest, AddRemoveNodeUndo) {
  PhCommandServer commands;
  PhGraphScene scene;

  auto node = std::make_shared<PhGraphNode>("X");
  auto *raw = node.get();
  commands.execute(
      std::make_unique<PhAddGraphNodeCommand>(&scene, std::move(node)));
  EXPECT_EQ(scene.getNodeCount(), 1u);

  commands.undo();
  EXPECT_EQ(scene.getNodeCount(), 0u);
  commands.redo();
  EXPECT_EQ(scene.getNodeCount(), 1u);

  commands.execute(std::make_unique<PhRemoveGraphNodeCommand>(&scene, raw));
  EXPECT_EQ(scene.getNodeCount(), 0u);
  commands.undo();
  EXPECT_EQ(scene.getNodeCount(), 1u);
}

TEST(PhGraphCommandTest, ConnectDisconnectUndo) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto *a = scene.addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out");
  auto *bin = b->addInput("in");

  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene, aout, bin));
  ASSERT_EQ(scene.getConnections().size(), 1u);
  auto *conn = scene.getConnections().front();

  commands.undo();
  EXPECT_EQ(scene.getConnections().size(), 0u);
  commands.redo();
  ASSERT_EQ(scene.getConnections().size(), 1u);

  commands.execute(
      std::make_unique<PhDisconnectGraphCommand>(&scene, conn));
  EXPECT_EQ(scene.getConnections().size(), 0u);
  commands.undo();
  EXPECT_EQ(scene.getConnections().size(), 1u);
}

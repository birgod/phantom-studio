#include <PhEngine.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/graph/PhAddGraphNodeCommand.hpp>
#include <command/graph/PhAddGroupSlotCommand.hpp>
#include <command/graph/PhConnectGraphCommand.hpp>
#include <command/graph/PhDisconnectGraphCommand.hpp>
#include <command/graph/PhEditGroupSlotCommand.hpp>
#include <command/graph/PhGroupNodesCommand.hpp>
#include <command/graph/PhPropertyPinCommand.hpp>
#include <command/graph/PhRemoveGraphNodeCommand.hpp>
#include <command/graph/PhRemoveGroupSlotCommand.hpp>
#include <command/graph/PhUngroupNodesCommand.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <core/PhObjectRegistry.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphAudioPreview.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphExecutor.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphTriggerState.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/ai/PhAgentNode.hpp>
#include <graph/nodes/ai/PhLlmNode.hpp>
#include <graph/nodes/data/PhDictionaryNodes.hpp>
#include <graph/nodes/data/PhListNodes.hpp>
#include <graph/nodes/data/PhTableNodes.hpp>
#include <graph/nodes/debug/PhLogNode.hpp>
#include <graph/nodes/device/PhActuatorNode.hpp>
#include <graph/nodes/device/PhSensorNodes.hpp>
#include <graph/nodes/flow/PhChangedNode.hpp>
#include <graph/nodes/flow/PhCounterNode.hpp>
#include <graph/nodes/flow/PhDebounceNode.hpp>
#include <graph/nodes/flow/PhDoNNode.hpp>
#include <graph/nodes/flow/PhFlipFlopNode.hpp>
#include <graph/nodes/flow/PhGateNode.hpp>
#include <graph/nodes/flow/PhIfNode.hpp>
#include <graph/nodes/flow/PhManualTriggerNode.hpp>
#include <graph/nodes/flow/PhOnceNode.hpp>
#include <graph/nodes/flow/PhSequenceNode.hpp>
#include <graph/nodes/flow/PhSwitchNode.hpp>
#include <graph/nodes/flow/PhThrottleNode.hpp>
#include <graph/nodes/flow/PhWhenNode.hpp>
#include <graph/nodes/graph/PhCommentNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/nodes/image/PhImageBlendNode.hpp>
#include <graph/nodes/image/PhImageConvertNode.hpp>
#include <graph/nodes/image/PhImageCropNode.hpp>
#include <graph/nodes/image/PhImageLoadNode.hpp>
#include <graph/nodes/image/PhImagePreviewNode.hpp>
#include <graph/nodes/image/PhImageResizeNode.hpp>
#include <graph/nodes/image/PhImageSaveNode.hpp>
#include <graph/nodes/image/PhImageToBase64Node.hpp>
#include <graph/nodes/image/PhImageToTextureNode.hpp>
#include <graph/nodes/image/PhTextureSourceNode.hpp>
#include <graph/nodes/image/PhVideoFrameNode.hpp>
#include <graph/nodes/math/PhBoolNode.hpp>
#include <graph/nodes/math/PhChanceNodes.hpp>
#include <graph/nodes/math/PhClampNode.hpp>
#include <graph/nodes/math/PhCompareNode.hpp>
#include <graph/nodes/math/PhCurveMapNode.hpp>
#include <graph/nodes/math/PhGradientMapNode.hpp>
#include <graph/nodes/math/PhLerpNode.hpp>
#include <graph/nodes/math/PhMapNode.hpp>
#include <graph/nodes/math/PhMathNode.hpp>
#include <graph/nodes/math/PhRandomNode.hpp>
#include <graph/nodes/math/PhRateNode.hpp>
#include <graph/nodes/math/PhSelectNode.hpp>
#include <graph/nodes/math/PhSineNode.hpp>
#include <graph/nodes/math/PhSmoothNode.hpp>
#include <graph/nodes/math/PhSpringNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <graph/nodes/math/PhVec2Node.hpp>
#include <graph/nodes/math/PhVec3Node.hpp>
#include <graph/nodes/network/PhHttpRequestNode.hpp>
#include <graph/nodes/network/PhHttpServerNode.hpp>
#include <graph/nodes/network/PhTcpClientNode.hpp>
#include <graph/nodes/network/PhTcpServerNode.hpp>
#include <graph/nodes/network/PhUdpReceiveNode.hpp>
#include <graph/nodes/network/PhUdpSendNode.hpp>
#include <graph/nodes/network/PhWakeOnLanNode.hpp>
#include <graph/nodes/network/PhWebSocketClientNode.hpp>
#include <graph/nodes/network/PhWebSocketServerNode.hpp>
#include <graph/nodes/os/PhComputerPowerNode.hpp>
#include <graph/nodes/os/PhProcessNode.hpp>
#include <graph/nodes/text/PhLookupNode.hpp>
#include <graph/nodes/text/PhTextNode.hpp>
#include <graph/nodes/text/PhTextNodes.hpp>
#include <graph/nodes/time/PhDateTimeFromTextNode.hpp>
#include <graph/nodes/time/PhDateTimeNode.hpp>
#include <graph/nodes/time/PhDelayNode.hpp>
#include <graph/nodes/time/PhNextTickNode.hpp>
#include <graph/nodes/time/PhTickNode.hpp>
#include <graph/nodes/time/PhTimeNode.hpp>
#include <graph/nodes/time/PhTimerNode.hpp>
#include <graph/nodes/time/PhTweenNode.hpp>
#include <graph/nodes/time/PhValueDelayNode.hpp>
#include <graph/nodes/variables/PhControlPanelNode.hpp>
#include <graph/nodes/variables/PhCueListNode.hpp>
#include <graph/nodes/variables/PhGetVariableNode.hpp>
#include <graph/nodes/variables/PhGoToPresetNode.hpp>
#include <graph/nodes/variables/PhMorphPresetsNode.hpp>
#include <graph/nodes/variables/PhOscQueryNode.hpp>
#include <graph/nodes/variables/PhSetVariableNode.hpp>
#include <math/PhVector.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/debug/PhPerformanceNode.hpp>
#include <scene/graph/nodes/scene/PhAssetNode.hpp>
#include <scene/graph/nodes/scene/PhCallMethodNode.hpp>
#include <scene/graph/nodes/scene/PhGetPropertyNode.hpp>
#include <scene/graph/nodes/scene/PhSetPropertyNode.hpp>
#include <scene/graph/nodes/scene/PhSnapshotNodes.hpp>
#include <serialization/PhArchive.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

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

template <typename Node>
void expectNodePolicy(PhGraphExecutionPolicy expected, const char *typeName) {
  Node node;
  EXPECT_EQ(node.executionPolicy(), expected) << typeName;
}

class CountingGraphNode : public PhGraphNode {
public:
  int processCount = 0;

  CountingGraphNode() {
    addInput("in", "number");
    addOutput("out", "number");
  }

  void process() override {
    ++processCount;
    auto inputPorts = inputs();
    auto outputPorts = outputs();
    if (!inputPorts.empty() && !outputPorts.empty())
      outputPorts.front()->setValue(inputPorts.front()->value());
  }
};

class ExecCountingGraphNode : public PhGraphNode {
public:
  int processCount = 0;

  ExecCountingGraphNode() {
    addExecInput("in");
    addOutput("count", "number");
  }

  void process() override {
    ++processCount;
    auto outputPorts = outputs();
    if (!outputPorts.empty())
      outputPorts.front()->setValue(processCount);
  }
};

class ManualExecSourceNode : public PhGraphNode {
public:
  int processCount = 0;

  ManualExecSourceNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::Manual);
    addExecOutput("out");
  }

  void process() override {
    ++processCount;
    auto outputPorts = outputs();
    if (!outputPorts.empty())
      outputPorts.front()->setValue(processCount);
  }
};

class LimitedExecLoopNode : public PhGraphNode {
public:
  int processCount = 0;
  int limit = 3;

  LimitedExecLoopNode() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    auto *input = addExecInput("in");
    input->setAllowsMultipleConnections(true);
    addExecOutput("again");
  }

  void process() override {
    ++processCount;
    if (processCount >= limit)
      return;
    auto outputPorts = outputs();
    if (!outputPorts.empty())
      outputPorts.front()->setValue(processCount);
  }
};

// Runs every frame and counts the pulses on its exec input, the way a player
// node reads its transport pins. The data ports only fix the run order.
class EveryFramePulseNode : public PhGraphNode {
public:
  int pulseCount = 0;
  uint64_t lastRevision = 0;

  EveryFramePulseNode() {
    addExecInput("in");
    addInput("after", "number");
    addOutput("order", "number");
  }

  void process() override {
    const uint64_t revision = findInput("in")->revision();
    if (revision != 0 && revision != lastRevision) {
      lastRevision = revision;
      ++pulseCount;
    }
  }
};

// Runs every frame and pulses each run.
class EveryFramePulserNode : public PhGraphNode {
public:
  uint64_t pulse = 0;

  EveryFramePulserNode() {
    addInput("after", "number");
    addOutput("order", "number");
    addExecOutput("out");
  }

  void process() override { findOutput("out")->setValue(++pulse); }
};

class LifecycleGraphNode : public PhGraphNode {
public:
  int loadCount = 0;
  int unloadCount = 0;
  int startCount = 0;
  int stopCount = 0;

  using PhGraphNode::PhGraphNode;

protected:
  void onLoad() override { ++loadCount; }
  void onUnload() override { ++unloadCount; }
  void onStart() override { ++startCount; }
  void onStop() override { ++stopCount; }
};

namespace {
PhSceneServer *installSceneServerForGraphTest() {
  auto server = std::make_unique<PhSceneServer>();
  auto *raw = server.get();
  raw->initialize();
  PhEngine::instance().registerSubsystem(std::move(server));
  return raw;
}
} // namespace

// ============================================================================
// PhGraphNode / PhGraphPort
// ============================================================================

TEST(PhGraphNodeTest, AddPorts) {
  PhGraphNode node("Math");
  auto *a = node.addInput("a", "float");
  auto *b = node.addInput("b", "float");
  auto *out = node.addOutput("out", "float");
  auto *exec = node.addExecOutput("tick");

  EXPECT_EQ(node.inputs().size(), 2u);
  EXPECT_EQ(node.outputs().size(), 2u);
  EXPECT_EQ(node.allPorts().size(), 4u);
  EXPECT_TRUE(a->isInput());
  EXPECT_TRUE(out->isOutput());
  EXPECT_TRUE(out->isData());
  EXPECT_TRUE(exec->isExec());
  EXPECT_EQ(b->dataType(), "float");
  EXPECT_EQ(node.findPort(a->id()), a);
  EXPECT_EQ(a->node(), &node);
}

TEST(PhGraphNodeTest, PortRevisionTracksValueChanges) {
  PhGraphNode node;
  auto *out = node.addOutput("out", "number");
  EXPECT_EQ(out->revision(), 0u);
  out->setValue(1.0);
  EXPECT_EQ(out->revision(), 1u);
  out->setValue(1.0);
  EXPECT_EQ(out->revision(), 1u);
  out->setValue(2.0);
  EXPECT_EQ(out->revision(), 2u);
}

TEST(PhGraphNodeTest, RemovePort) {
  PhGraphNode node;
  auto *a = node.addInput("a");
  node.addOutput("out");
  node.removePort(a);
  EXPECT_EQ(node.allPorts().size(), 1u);
}

// ============================================================================
// PhGraphScene: nodes & connections
// ============================================================================

TEST(PhGraphSceneTest, AddRemoveNodes) {
  PhGraphScene scene;
  auto *n1 = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *n2 = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  EXPECT_EQ(scene.graph().nodeCount(), 2u);
  EXPECT_EQ(scene.graph().findNode(n1->id()), n1);

  scene.graph().removeNode(n2);
  EXPECT_EQ(scene.graph().nodeCount(), 1u);
  EXPECT_EQ(scene.graph().nodes().front(), n1);
}

TEST(PhGraphSceneTest, AddNodeStartsWhenSceneIsRunning) {
  PhGraphScene scene;
  scene.start();

  auto node = std::make_shared<LifecycleGraphNode>("RuntimeNode");
  auto *raw = node.get();
  scene.graph().addNode(std::move(node));

  EXPECT_EQ(raw->loadCount, 1);
  EXPECT_EQ(raw->startCount, 1);
  EXPECT_TRUE(raw->isLoaded());
  EXPECT_TRUE(raw->isStarted());
}

TEST(PhGraphSceneTest, DetachNodeStopsAndUnloadsNode) {
  PhGraphScene scene;
  auto node = std::make_shared<LifecycleGraphNode>("Detached");
  auto *raw = node.get();
  scene.graph().addNode(std::move(node));

  scene.start();
  ASSERT_EQ(raw->loadCount, 1);
  ASSERT_EQ(raw->startCount, 1);

  auto detached = scene.graph().detachNode(raw);

  ASSERT_NE(detached, nullptr);
  EXPECT_EQ(raw->stopCount, 1);
  EXPECT_EQ(raw->unloadCount, 1);
  EXPECT_FALSE(raw->isStarted());
  EXPECT_FALSE(raw->isLoaded());
  EXPECT_EQ(raw->graph(), nullptr);
}

TEST(PhGraphSceneTest, DestructorStopsAndUnloadsRunningScene) {
  auto scene = std::make_unique<PhGraphScene>();
  auto node = std::make_shared<LifecycleGraphNode>("Owned");
  auto *raw = node.get();
  scene->graph().addNode(node);

  scene->start();
  ASSERT_EQ(raw->loadCount, 1);
  ASSERT_EQ(raw->startCount, 1);

  scene.reset();

  EXPECT_EQ(raw->stopCount, 1);
  EXPECT_EQ(raw->unloadCount, 1);
  EXPECT_FALSE(raw->isStarted());
  EXPECT_FALSE(raw->isLoaded());
}

TEST(PhGraphSceneTest, ConnectValidation) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "float");
  auto *bout = b->addOutput("out", "float");
  auto *bexecOut = b->addExecOutput("again");
  auto *bexecIn = b->addExecInput("exec");

  // output -> input is valid
  EXPECT_TRUE(scene.graph().canConnect(aout, bin));
  // input -> output is invalid (but connect() normalizes order)
  EXPECT_FALSE(scene.graph().canConnect(bin, aout));
  // data edges on the same node are invalid, but exec self-loops are scheduled.
  EXPECT_FALSE(scene.graph().canConnect(bout, bin));
  EXPECT_TRUE(scene.graph().canConnect(bexecOut, bexecIn));

  auto *c = scene.graph().connect(bin, aout); // reversed args, should normalize
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(c->fromPort(), aout);
  EXPECT_EQ(c->toPort(), bin);
  EXPECT_EQ(scene.graph().connections().size(), 1u);
}

TEST(PhGraphSceneTest, TypeMismatchRejected) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "string");
  EXPECT_FALSE(scene.graph().canConnect(aout, bin));
  EXPECT_EQ(scene.graph().connect(aout, bin), nullptr);
}

// A shader's pins are worked out on the GPU: numbers of any width go into one
// another, and nothing a graph that runs has goes into them.
TEST(PhGraphSceneTest, ShaderPinsConnectAmongThemselves) {
  PhGraphNode from;
  PhGraphNode to;
  const auto connects = [&](const char *out, const char *in) {
    return PhGraphContainer::canConnect(from.addDataOutput(out, out),
                                        to.addInput(in, in));
  };
  EXPECT_TRUE(connects("float3", "float"));
  EXPECT_TRUE(connects("float", "floatN"));
  EXPECT_TRUE(connects("texture2d", "texture2d"));
  EXPECT_FALSE(connects("texture2d", "float4"));
  EXPECT_FALSE(connects("number", "float"));
  EXPECT_FALSE(connects("any", "float"));
  EXPECT_FALSE(connects("float", "any"));
}

// What a shader is made of is no node of a graph that runs, nor the other way.
TEST(PhGraphSceneTest, AFamilyOfGraphsHasNodesOfItsOwn) {
  PhGraph plays;
  PhGraph shader;
  shader.setFamily("shader");
  const auto has = [](const PhGraph &graph, const std::string &type) {
    const auto names = graph.nodeTypeNames();
    return std::ranges::find(names, type) != names.end();
  };
  EXPECT_TRUE(has(plays, "MathNode"));
  EXPECT_FALSE(has(shader, "MathNode"));
}

TEST(PhGraphSceneTest, PortKindMismatchRejected) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *exec = a->addExecOutput("tick");
  auto *data = b->addInput("in", "any");

  EXPECT_FALSE(scene.graph().canConnect(exec, data));
  EXPECT_EQ(scene.graph().connect(exec, data), nullptr);
}

TEST(PhGraphSceneTest, RemoveNodeDropsConnections) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  scene.graph().connect(a->addOutput("out"), b->addInput("in"));
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  scene.graph().removeNode(a);
  EXPECT_EQ(scene.graph().connections().size(), 0u);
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
    return scene.graph().addNode(node);
  };

  // chain: 1 -> 2 -> 3
  auto *n1 = static_cast<ProcessOrderNode *>(make(1));
  auto *n2 = static_cast<ProcessOrderNode *>(make(2));
  auto *n3 = static_cast<ProcessOrderNode *>(make(3));
  scene.graph().connect(n1->outputs()[0], n2->inputs()[0]);
  scene.graph().connect(n2->outputs()[0], n3->inputs()[0]);

  scene.graph().process();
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

// An exec pin's value is how many pulses it has carried. Saved and read back,
// it would arrive as a fresh pulse on opening: a node watching the pin would
// run its command as the graph loads. A data pin keeps its value.
TEST(PhGraphArchiveTest, AnExecPinOpensWithoutAPulse) {
  PhGraphScene scene;
  auto *node = scene.graph().addNode(std::make_shared<PhGraphNode>("Watcher"));
  auto *go = node->addExecInput("go");
  auto *amount = node->addInput("amount", "number");
  go->receivePulse();
  amount->setValue(PhVariant(0.5));

  PhArchive archive = scene.saveArchive();
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));
  auto *again = loaded.graph().findNode(node->id());
  ASSERT_NE(again, nullptr);
  EXPECT_EQ(again->findInput("go")->revision(), 0u) << "no pulse on opening";
  EXPECT_FALSE(again->findInput("go")->value().isValid());
  EXPECT_DOUBLE_EQ(again->findInput("amount")->value().toReal(), 0.5);

  // A file written before exec values were left out opens quietly too.
  for (auto &n : archive["nodes"].elements())
    for (auto &port : n["ports"].elements())
      if (port.find("name") && port.find("name")->asString() == "go")
        port["value"] = int64_t{3};
  PhGraphScene old;
  ASSERT_TRUE(old.loadArchive(archive));
  EXPECT_EQ(old.graph().findNode(node->id())->findInput("go")->revision(), 0u);

  // So does one that says the kind by its number.
  for (auto &n : archive["nodes"].elements())
    for (auto &port : n["ports"].elements())
      if (port.find("name") && port.find("name")->asString() == "go")
        port["kind"] = int64_t{1};
  PhGraphScene numbered;
  ASSERT_TRUE(numbered.loadArchive(archive));
  auto *counted = numbered.graph().findNode(node->id())->findInput("go");
  EXPECT_TRUE(counted->isExec());
  EXPECT_EQ(counted->revision(), 0u);
}

// An output is what the node last worked out. Kept in the archive, a running
// graph whose outputs move every frame would never match its saved form.
TEST(PhGraphArchiveTest, ADataOutputIsNotWrittenDown) {
  PhGraphScene scene;
  auto *node = scene.graph().addNode(std::make_shared<PhGraphNode>("Player"));
  auto *from = node->addInput("from", "number");
  auto *position = node->addOutput("position", "number");
  from->setValue(PhVariant(1.5));
  position->setValue(PhVariant(12.0));

  const PhArchive saved = scene.saveArchive();
  position->setValue(PhVariant(13.0));
  EXPECT_TRUE(scene.saveArchive() == saved)
      << "a moving output is no change to the graph";

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(saved));
  auto *again = loaded.graph().findNode(node->id());
  ASSERT_NE(again, nullptr);
  EXPECT_DOUBLE_EQ(again->findInput("from")->value().toReal(), 1.5);
  EXPECT_FALSE(again->findOutput("position")->value().isValid());
}

TEST(PhGraphArchiveTest, SceneRoundTrip) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  a->setPosition({10.0f, 20.0f});
  auto *aout = a->addOutput("out", "float");
  auto *bin = b->addInput("in", "float");
  scene.graph().connect(aout, bin);

  PhArchive archive = scene.saveArchive();

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));

  ASSERT_EQ(loaded.graph().nodeCount(), 2u);
  auto *la = loaded.graph().findNode(a->id());
  auto *lb = loaded.graph().findNode(b->id());
  ASSERT_NE(la, nullptr);
  ASSERT_NE(lb, nullptr);
  EXPECT_EQ(la->name(), "A");
  EXPECT_FLOAT_EQ(la->position().x(), 10.0f);
  EXPECT_FLOAT_EQ(la->position().y(), 20.0f);

  ASSERT_EQ(loaded.graph().connections().size(), 1u);
  auto *conn = loaded.graph().connections().front();
  ASSERT_TRUE(conn->isValid());
  EXPECT_EQ(conn->fromPort()->node(), la);
  EXPECT_EQ(conn->toPort()->node(), lb);
}

// How the canvas draws a node is part of the file, the way its width is.
TEST(PhGraphArchiveTest, NodeLayoutRoundTrips) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  a->setCollapsed(true);
  a->setParamsVisible(false);
  a->setPreviewVisible(true);
  a->setPreviewPort("out");

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(scene.saveArchive()));
  auto *la = loaded.graph().findNode(a->id());
  auto *lb = loaded.graph().findNode(b->id());
  ASSERT_NE(la, nullptr);
  ASSERT_NE(lb, nullptr);
  EXPECT_TRUE(la->collapsed());
  EXPECT_FALSE(la->paramsVisible());
  EXPECT_TRUE(la->previewVisible());
  EXPECT_EQ(la->previewPort(), "out");
  EXPECT_FALSE(lb->collapsed());
  EXPECT_TRUE(lb->paramsVisible());
  EXPECT_FALSE(lb->previewVisible());
  EXPECT_EQ(lb->previewPort(), "");
}

// The points a wire is led through, and nothing of a wire that has none.
TEST(PhGraphArchiveTest, AWiresPointsRoundTrip) {
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *wire = scene.graph().connect(a->addOutput("out", "float"),
                                     b->addInput("in", "float"));
  EXPECT_EQ(scene.graph().dumpArchive().find("points"), std::string::npos);
  wire->setPoints({{120.5f, 40.0f}, {-60.0f, 200.0f}});

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(scene.saveArchive()));
  ASSERT_EQ(loaded.graph().connections().size(), 1u);
  const auto &points = loaded.graph().connections().front()->points();
  ASSERT_EQ(points.size(), 2u);
  EXPECT_FLOAT_EQ(points[0].x(), 120.5f);
  EXPECT_FLOAT_EQ(points[1].x(), -60.0f);
  EXPECT_FLOAT_EQ(points[1].y(), 200.0f);
}

namespace {
std::shared_ptr<PhAudioBuffer> monoBlock(int frames, float value,
                                         int64_t ptsNs = 0) {
  return std::make_shared<PhAudioBuffer>(
      std::vector<float>(static_cast<size_t>(frames), value), 1, 8000, ptsNs);
}
} // namespace

// 8 kHz over a 3 s window of 240 columns: 100 frames a column.
TEST(PhGraphAudioPreviewTest, FoldsEveryBlockInOnce) {
  PhGraphAudioPreview wave;
  auto block = monoBlock(1000, 0.5f);
  wave.append(block);
  wave.append(block); // still on the pin next tick: not a second second
  wave.advance(10.0);
  EXPECT_EQ(wave.peaks().size(), 2u * 10);
  wave.append(monoBlock(550, -0.25f, 1));
  wave.advance(10.0);
  const auto peaks = wave.peaks();
  ASSERT_EQ(peaks.size(), 2u * 15); // the last 50 frames wait for more
  EXPECT_FLOAT_EQ(peaks.front(), 0.5f);
  EXPECT_FLOAT_EQ(peaks.back(), -0.25f);
  EXPECT_EQ(wave.sampleRate(), 8000);
  EXPECT_EQ(wave.channels(), 1);
}

// A whole utterance arrives as one block (what an Audio Out is given): it
// crosses the strip while it plays, not the moment it lands.
TEST(PhGraphAudioPreviewTest, DrawsALongBlockAsItPlays) {
  PhGraphAudioPreview wave;
  wave.append(monoBlock(8000 * 5, 0.5f));
  EXPECT_TRUE(wave.peaks().empty());
  wave.advance(1.0);
  // A second's worth, a little more while catching up with a long queue.
  EXPECT_GE(wave.peaks().size(), 2u * 80);
  EXPECT_LE(wave.peaks().size(), 2u * 81);
  for (int i = 0; i < 10; ++i)
    wave.advance(0.5);
  EXPECT_EQ(wave.peaks().size(), 2u * PhGraphAudioPreview::kColumns);
}

TEST(PhGraphAudioPreviewTest, KeepsOnlyTheWindow) {
  PhGraphAudioPreview wave;
  wave.append(monoBlock(8000 * 5, 0.1f));
  wave.append(monoBlock(8000, 0.9f, 1));
  wave.advance(10.0);
  const auto peaks = wave.peaks();
  ASSERT_EQ(peaks.size(), 2u * PhGraphAudioPreview::kColumns);
  // The newest second is the right third of the strip.
  EXPECT_FLOAT_EQ(peaks[2 * 159 + 1], 0.1f);
  EXPECT_FLOAT_EQ(peaks[2 * 160 + 1], 0.9f);
}

TEST(PhGraphSceneTest, RecordsAudioForOpenPreviewsOnly) {
  PhGraphScene scene;
  auto *node = scene.graph().addNode(std::make_shared<PhGraphNode>("Mic"));
  auto *out = node->addOutput("audio", "audio");
  scene.start();

  out->setValue(PhVariant(monoBlock(800, 0.5f)));
  scene.update(0.016);
  EXPECT_EQ(scene.graph().audioPreview(out->id()), nullptr);

  node->setPreviewVisible(true);
  scene.update(0.1); // the block's own length
  ASSERT_NE(scene.graph().audioPreview(out->id()), nullptr);
  EXPECT_EQ(scene.graph().audioPreview(out->id())->peaks().size(), 2u * 8);

  // Nothing new this tick: the waveform stays.
  out->setValue(PhVariant());
  scene.update(0.016);
  ASSERT_NE(scene.graph().audioPreview(out->id()), nullptr);

  node->setPreviewVisible(false);
  scene.update(0.016);
  EXPECT_EQ(scene.graph().audioPreview(out->id()), nullptr);
  scene.stop();
}

TEST(PhGraphArchiveTest, LoadSceneStopsAndUnloadsExistingNodes) {
  PhGraphScene scene;
  auto node = std::make_shared<LifecycleGraphNode>("Old");
  auto *raw = node.get();
  scene.graph().addNode(node);

  scene.start();
  ASSERT_EQ(raw->loadCount, 1);
  ASSERT_EQ(raw->startCount, 1);

  PhGraphScene emptyScene;
  const PhArchive archive = emptyScene.saveArchive();
  ASSERT_TRUE(scene.loadArchive(archive));

  EXPECT_EQ(raw->stopCount, 1);
  EXPECT_EQ(raw->unloadCount, 1);
  EXPECT_EQ(scene.graph().nodeCount(), 0u);
}

// ============================================================================
// Group nodes (hierarchy / sub-graph)
// ============================================================================

namespace {
// A Group in `container`, its Graph Input declaring `inputs` and its Graph
// Output `outputs`.
struct GroupEnds {
  PhGroupNode *group = nullptr;
  PhGraphInputNode *in = nullptr;
  PhGraphOutputNode *out = nullptr;
};
GroupEnds addGroup(PhGraphNode *added, const std::vector<std::string> &inputs,
                   const std::vector<std::string> &outputs) {
  GroupEnds ends;
  ends.group = static_cast<PhGroupNode *>(added);
  for (auto *node : ends.group->container().nodes()) {
    if (auto *in = dynamic_cast<PhGraphInputNode *>(node))
      ends.in = in;
    if (auto *out = dynamic_cast<PhGraphOutputNode *>(node))
      ends.out = out;
  }
  ends.in->setParameters(inputs);
  ends.out->setResults(outputs);
  return ends;
}

// Builds a group with inputs "x","y" and output "sum" wrapping an internal
// PhMathNode add. Returns the group; out-params receive the external port ids.
PhGroupNode *buildAdderGroup(PhGraphScene &scene, std::string &xExt,
                             std::string &yExt, std::string &sumExt) {
  const GroupEnds ends =
      addGroup(scene.graph().addNode(std::make_shared<PhGroupNode>("Adder")),
               {"x", "y"}, {"sum"});
  auto *group = ends.group;

  auto math = std::make_shared<PhMathNode>();
  math->setOperation(PhMathNode::Operation::Add);
  auto *mp = group->addNode(math);

  group->container().connect(ends.in->findOutput("x"), mp->inputs()[0]);
  group->container().connect(ends.in->findOutput("y"), mp->inputs()[1]);
  group->container().connect(mp->outputs()[0], ends.out->findInput("sum"));

  xExt = group->findInput("x")->id();
  yExt = group->findInput("y")->id();
  sumExt = group->findOutput("sum")->id();
  return group;
}
} // namespace

TEST(PhGraphGroupTest, DataFlowsThroughGroupBoundary) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  a->setValue(2.0);
  b->setValue(3.0);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *lp = scene.graph().addNode(log);

  std::string xExt, yExt, sumExt;
  auto *group = buildAdderGroup(scene, xExt, yExt, sumExt);

  scene.graph().connect(ap->outputs()[0], group->findPort(xExt));
  scene.graph().connect(bp->outputs()[0], group->findPort(yExt));
  scene.graph().connect(group->findPort(sumExt), lp->inputs()[0]);

  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);
}

TEST(PhGraphGroupTest, GroupNodesAreCollectedRecursively) {
  PhGraphScene scene;
  std::string xExt, yExt, sumExt;
  auto *group = buildAdderGroup(scene, xExt, yExt, sumExt);
  // Root sees only the group; recursive walk sees its ends + internal math.
  EXPECT_EQ(scene.graph().nodeCount(), 1u);
  EXPECT_GE(scene.graph().allNodesRecursive().size(),
            4u); // group + Graph Input + Graph Output + math
  EXPECT_EQ(scene.graph().findNodeRecursive(group->id()), group);
}

TEST(PhGraphGroupTest, SerializationRoundTrip) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  a->setValue(4.0);
  b->setValue(6.0);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *lp = scene.graph().addNode(log);
  std::string xExt, yExt, sumExt;
  auto *group = buildAdderGroup(scene, xExt, yExt, sumExt);
  scene.graph().connect(ap->outputs()[0], group->findPort(xExt));
  scene.graph().connect(bp->outputs()[0], group->findPort(yExt));
  scene.graph().connect(group->findPort(sumExt), lp->inputs()[0]);

  PhArchive archive = scene.saveArchive();
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));

  auto *loadedGroup =
      dynamic_cast<PhGroupNode *>(loaded.graph().findNode(group->id()));
  ASSERT_NE(loadedGroup, nullptr);
  EXPECT_EQ(loadedGroup->interfaceSlots().size(), 3u);
  EXPECT_EQ(loadedGroup->mode(), PhGraphMode::Always);
  EXPECT_NE(loadedGroup->findInput("x"), nullptr);
  EXPECT_NE(loadedGroup->findOutput("sum"), nullptr);

  auto *loadedLog =
      dynamic_cast<PhLogNode *>(loaded.graph().findNode(log->id()));
  ASSERT_NE(loadedLog, nullptr);
  loaded.graph().process();
  EXPECT_DOUBLE_EQ(loadedLog->lastValue().toReal(), 10.0);
}

TEST(PhGraphGroupTest, InstantiateAssignsFreshIds) {
  PhGraphScene scene;
  std::string xExt, yExt, sumExt;
  auto *group = buildAdderGroup(scene, xExt, yExt, sumExt);

  PhArchive archive = PhGraphArchive::saveNode(*group);
  auto first = PhGraphArchive::instantiateNode(archive);
  auto second = PhGraphArchive::instantiateNode(archive);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);

  auto ids = [](PhGraphNode *n) {
    std::vector<std::string> out;
    auto *g = dynamic_cast<PhContainerNode *>(n);
    out.push_back(n->id());
    for (auto *p : n->allPorts())
      out.push_back(p->id());
    if (g)
      for (auto *child : g->container().nodes()) {
        out.push_back(child->id());
        for (auto *p : child->allPorts())
          out.push_back(p->id());
      }
    return out;
  };

  auto firstIds = ids(first.get());
  auto secondIds = ids(second.get());
  for (const auto &fid : firstIds)
    for (const auto &sid : secondIds)
      EXPECT_NE(fid, sid) << "instances must not share ids";

  // A fresh instance keeps its own valid interface and still computes.
  auto *g1 = dynamic_cast<PhGroupNode *>(first.get());
  ASSERT_NE(g1, nullptr);
  EXPECT_EQ(g1->interfaceSlots().size(), 3u);
}

TEST(PhGraphGroupTest, ExecFlowsThroughGroupBoundary) {
  PhGraphScene scene;
  const GroupEnds ends = addGroup(
      scene.graph().addNode(std::make_shared<PhGroupNode>("ExecGroup")),
      {"trigger (pulse)"}, {});

  auto counter = std::make_shared<ExecCountingGraphNode>();
  auto *cp = ends.group->addNode(counter);
  ends.group->container().connect(ends.in->findOutput("trigger"),
                                  cp->inputs()[0]);

  auto tick = std::make_shared<PhTickNode>();
  auto *tp = scene.graph().addNode(tick);
  scene.graph().connect(tp->outputs()[0], ends.group->findInput("trigger"));

  scene.start();
  scene.update(0.016);
  scene.stop();
  EXPECT_GT(counter->processCount, 0);
}

TEST(PhGraphGroupTest, NestedGroupsFlattenTransparently) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  value->setValue(7.0);
  auto *vp = scene.graph().addNode(value);
  auto *lp = scene.graph().addNode(log);

  // Outer group with a single pass-through pair wrapping an inner group that
  // also passes through.
  const GroupEnds outer =
      addGroup(scene.graph().addNode(std::make_shared<PhGroupNode>("Outer")),
               {"in"}, {"out"});
  const GroupEnds inner =
      addGroup(outer.group->addNode(std::make_shared<PhGroupNode>("Inner")),
               {"in"}, {"out"});
  inner.group->container().connect(inner.in->findOutput("in"),
                                   inner.out->findInput("out"));
  outer.group->container().connect(outer.in->findOutput("in"),
                                   inner.group->findInput("in"));
  outer.group->container().connect(inner.group->findOutput("out"),
                                   outer.out->findInput("out"));

  scene.graph().connect(vp->outputs()[0], outer.group->findInput("in"));
  scene.graph().connect(outer.group->findOutput("out"), lp->inputs()[0]);

  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 7.0);
}

// The slots of what has anchors for its ends, as a For Each has.
TEST(PhGraphGroupTest, AddAndRemoveInterfaceSlotCommands) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  value->setValue(11.0);
  auto *vp = scene.graph().addNode(value);
  auto *lp = scene.graph().addNode(log);
  auto *group = static_cast<PhContainerNode *>(
      scene.graph().addNode(std::make_shared<PhContainerNode>("G")));

  // Manually add an input and an output slot via the commands.
  commands.execute(std::make_unique<PhAddGroupSlotCommand>(
      &scene.graph(), group->id(), PhGraphPortDirection::Input, "x"));
  commands.execute(std::make_unique<PhAddGroupSlotCommand>(
      &scene.graph(), group->id(), PhGraphPortDirection::Output, "y"));
  ASSERT_EQ(group->interfaceSlots().size(), 2u);
  const auto in = group->interfaceSlots()[0];
  const auto out = group->interfaceSlots()[1];

  // Wire value -> group.x -> (inside) -> group.y -> log so a pass-through
  // works, using the group container for the internal straight wire.
  scene.graph().connect(vp->outputs()[0], group->findPort(in.externalPortId));
  group->container().connect(group->inputAnchor()->findPort(in.proxyPortId),
                             group->outputAnchor()->findPort(out.proxyPortId));
  scene.graph().connect(group->findPort(out.externalPortId), lp->inputs()[0]);

  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 11.0);

  // Undo the output slot: it and its ports disappear (connections drop).
  commands.undo();
  EXPECT_EQ(group->interfaceSlots().size(), 1u);
  EXPECT_EQ(scene.graph().findPort(out.externalPortId), nullptr);

  // Redo restores the same ids so the earlier wiring still resolves.
  commands.redo();
  ASSERT_EQ(group->interfaceSlots().size(), 2u);
  EXPECT_NE(scene.graph().findPort(out.externalPortId), nullptr);
  scene.graph().rebindConnections();
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 11.0);

  // Removing a slot via its command is undoable and keeps ids stable.
  commands.execute(std::make_unique<PhRemoveGroupSlotCommand>(
      &scene.graph(), group->id(), out.id));
  EXPECT_EQ(group->interfaceSlots().size(), 1u);
  commands.undo();
  ASSERT_EQ(group->interfaceSlots().size(), 2u);
  EXPECT_NE(scene.graph().findPort(out.externalPortId), nullptr);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 11.0);
}

TEST(PhGraphGroupTest, EditInterfaceSlotRenameAndRetype) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto *group = static_cast<PhContainerNode *>(
      scene.graph().addNode(std::make_shared<PhContainerNode>("G")));
  const std::string slotId =
      group->addSlot(PhGraphPortDirection::Input, "x", "any");
  const auto slot = *group->findSlot(slotId);

  commands.execute(std::make_unique<PhEditGroupSlotCommand>(
      &scene.graph(), group->id(), slotId, "renamed", "number",
      PhGraphPortKind::Data));

  EXPECT_EQ(group->findSlot(slotId)->name, "renamed");
  EXPECT_EQ(group->findSlot(slotId)->dataType, "number");
  // Both faces (external port + proxy pin) follow the edit.
  EXPECT_EQ(scene.graph().findPort(slot.externalPortId)->name(), "renamed");
  EXPECT_EQ(scene.graph().findPort(slot.externalPortId)->dataType(), "number");
  EXPECT_EQ(scene.graph().findPort(slot.proxyPortId)->dataType(), "number");

  commands.undo();
  EXPECT_EQ(group->findSlot(slotId)->name, "x");
  EXPECT_EQ(group->findSlot(slotId)->dataType, "any");
  EXPECT_EQ(scene.graph().findPort(slot.externalPortId)->dataType(), "any");

  commands.redo();
  EXPECT_EQ(group->findSlot(slotId)->name, "renamed");
  EXPECT_EQ(group->findSlot(slotId)->dataType, "number");
}

TEST(PhGraphGroupTest, FlipInterfaceSlotToExecTrigger) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto *vp = scene.graph().addNode(value);
  auto *group = static_cast<PhContainerNode *>(
      scene.graph().addNode(std::make_shared<PhContainerNode>("G")));
  const std::string slotId =
      group->addSlot(PhGraphPortDirection::Input, "x", "any");
  const auto slot = *group->findSlot(slotId);

  // A data connection into the slot's external face.
  scene.graph().connect(vp->outputs()[0], group->findPort(slot.externalPortId));
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  ASSERT_TRUE(scene.graph().findPort(slot.externalPortId)->isData());

  // Flip the slot to an exec trigger: kind changes on both faces and the now
  // cross-kind data connection is dropped.
  commands.execute(std::make_unique<PhEditGroupSlotCommand>(
      &scene.graph(), group->id(), slotId, "trigger", "exec",
      PhGraphPortKind::Exec));
  EXPECT_TRUE(group->findSlot(slotId)->kind == PhGraphPortKind::Exec);
  EXPECT_TRUE(scene.graph().findPort(slot.externalPortId)->isExec());
  EXPECT_TRUE(scene.graph().findPort(slot.proxyPortId)->isExec());
  EXPECT_EQ(scene.graph().connections().size(), 0u); // dropped

  // Undo restores the data kind and the connection.
  commands.undo();
  EXPECT_TRUE(scene.graph().findPort(slot.externalPortId)->isData());
  EXPECT_EQ(scene.graph().connections().size(), 1u);

  commands.redo();
  EXPECT_TRUE(scene.graph().findPort(slot.externalPortId)->isExec());
  EXPECT_EQ(scene.graph().connections().size(), 0u);
}

TEST(PhGraphGroupTest, UngroupRestoresFlatGraph) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  auto log = std::make_shared<PhLogNode>();
  a->setValue(9.0);
  b->setValue(4.0);
  math->setOperation(PhMathNode::Operation::Subtract);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  auto *lp = scene.graph().addNode(log);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], mp->inputs()[1]);
  scene.graph().connect(mp->outputs()[0], lp->inputs()[0]);

  commands.execute(std::make_unique<PhGroupNodesCommand>(
      &scene.graph(), std::string{}, std::vector<std::string>{math->id()}));
  auto *group = dynamic_cast<PhGroupNode *>(scene.graph().nodes().back());
  ASSERT_NE(group, nullptr);
  scene.graph().process();
  ASSERT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);

  // Ungroup: math returns to the root and the wiring is reconnected directly.
  commands.execute(std::make_unique<PhUngroupNodesCommand>(
      &scene.graph(), std::string{}, group->id()));
  EXPECT_NE(scene.graph().findNode(math->id()), nullptr);
  EXPECT_EQ(dynamic_cast<PhGroupNode *>(scene.graph().nodes().back()) == group,
            false); // group detached from the scene
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);

  // Undo re-groups; redo dissolves again. Both keep the result correct.
  commands.undo();
  EXPECT_EQ(scene.graph().findNode(math->id()),
            nullptr); // back inside the group
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);

  commands.redo();
  EXPECT_NE(scene.graph().findNode(math->id()), nullptr);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);
}

TEST(PhGraphGroupTest, GroupNodesCommandPromotesBoundaries) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  auto log = std::make_shared<PhLogNode>();
  a->setValue(8.0);
  b->setValue(5.0);
  math->setOperation(PhMathNode::Operation::Subtract);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  auto *lp = scene.graph().addNode(log);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], mp->inputs()[1]);
  scene.graph().connect(mp->outputs()[0], lp->inputs()[0]);

  scene.graph().process();
  ASSERT_DOUBLE_EQ(log->lastValue().toReal(), 3.0);

  // Group just the math node: 2 inbound edges -> 2 input slots, 1 outbound
  // edge -> 1 output slot. Result must still evaluate to 3.
  commands.execute(std::make_unique<PhGroupNodesCommand>(
      &scene.graph(), std::string{}, std::vector<std::string>{mp->id()}));

  ASSERT_EQ(scene.graph().nodeCount(),
            4u); // a, b, log, group (math moved inside)
  auto *group = dynamic_cast<PhGroupNode *>(scene.graph().nodes().back());
  ASSERT_NE(group, nullptr);
  EXPECT_EQ(group->interfaceSlots().size(), 3u);
  EXPECT_EQ(scene.graph().findNode(math->id()), nullptr); // moved into group
  EXPECT_NE(scene.graph().findNodeRecursive(math->id()), nullptr);

  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 3.0);

  // Undo restores the flat graph and wiring.
  commands.undo();
  EXPECT_EQ(scene.graph().nodeCount(), 4u); // a, b, math, log
  EXPECT_NE(scene.graph().findNode(math->id()), nullptr);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 3.0);

  // Redo re-groups and still evaluates.
  commands.redo();
  scene.graph().process();
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 3.0);
  EXPECT_EQ(scene.graph().findNode(math->id()), nullptr);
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
      std::make_unique<PhAddGraphNodeCommand>(&scene.graph(), std::move(node)));
  EXPECT_EQ(scene.graph().nodeCount(), 1u);

  commands.undo();
  EXPECT_EQ(scene.graph().nodeCount(), 0u);
  commands.redo();
  EXPECT_EQ(scene.graph().nodeCount(), 1u);

  commands.execute(
      std::make_unique<PhRemoveGraphNodeCommand>(&scene.graph(), raw));
  EXPECT_EQ(scene.graph().nodeCount(), 0u);
  commands.undo();
  EXPECT_EQ(scene.graph().nodeCount(), 1u);
}

TEST(PhGraphCommandTest, RemoveNestedNodeUndo) {
  PhCommandServer commands;
  PhGraphScene scene;

  auto *group = static_cast<PhContainerNode *>(
      scene.graph().addNode(std::make_shared<PhContainerNode>("Group")));
  auto nested = std::make_shared<PhGraphNode>("Nested");
  auto sibling = std::make_shared<PhGraphNode>("Sibling");
  auto *nestedRaw = group->addNode(nested);
  auto *siblingRaw = group->addNode(sibling);
  auto *nestedOut = nestedRaw->addOutput("out");
  auto *siblingIn = siblingRaw->addInput("in");
  ASSERT_NE(group->container().connect(nestedOut, siblingIn), nullptr);

  const std::string groupId = group->id();
  const std::string nestedId = nestedRaw->id();
  commands.execute(std::make_unique<PhRemoveGraphNodeCommand>(
      &scene.graph(), nestedRaw, groupId));

  EXPECT_EQ(scene.graph().findNodeRecursive(nestedId), nullptr);
  EXPECT_TRUE(group->container().connectionsForNode(siblingRaw).empty());

  commands.undo();
  EXPECT_EQ(scene.graph().findNodeRecursive(nestedId), nestedRaw);
  EXPECT_EQ(nestedRaw->parent(), group);
  EXPECT_EQ(group->container().connectionsForNode(siblingRaw).size(), 1u);

  commands.redo();
  EXPECT_EQ(scene.graph().findNodeRecursive(nestedId), nullptr);
  EXPECT_TRUE(group->container().connectionsForNode(siblingRaw).empty());
}

TEST(PhGraphCommandTest, ConnectDisconnectUndo) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *aout = a->addOutput("out");
  auto *bin = b->addInput("in");

  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), aout, bin));
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  auto *conn = scene.graph().connections().front();

  commands.undo();
  EXPECT_EQ(scene.graph().connections().size(), 0u);
  commands.redo();
  ASSERT_EQ(scene.graph().connections().size(), 1u);

  commands.execute(
      std::make_unique<PhDisconnectGraphCommand>(&scene.graph(), conn));
  EXPECT_EQ(scene.graph().connections().size(), 0u);
  commands.undo();
  EXPECT_EQ(scene.graph().connections().size(), 1u);
}

TEST(PhGraphCommandTest, SingleInputReplacedByLatestConnection) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *c = scene.graph().addNode(std::make_shared<PhGraphNode>("C"));
  auto *aout = a->addOutput("out");
  auto *bout = b->addOutput("out");
  auto *cin = c->addInput("in");

  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), aout, cin));
  ASSERT_EQ(scene.graph().connections().size(), 1u);

  // The second connection displaces the first (single-value input).
  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), bout, cin));
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  EXPECT_EQ(scene.graph().connections().front()->fromPort(), bout);

  // Undo removes the new connection and restores the displaced one.
  commands.undo();
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  EXPECT_EQ(scene.graph().connections().front()->fromPort(), aout);

  commands.redo();
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  EXPECT_EQ(scene.graph().connections().front()->fromPort(), bout);

  // Multi-connection inputs keep the existing connections.
  cin->setAllowsMultipleConnections(true);
  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), aout, cin));
  EXPECT_EQ(scene.graph().connections().size(), 2u);
}

TEST(PhGraphCommandTest, ExecInputKeepsEveryConnection) {
  PhCommandServer commands;
  PhGraphScene scene;
  auto *a = scene.graph().addNode(std::make_shared<PhGraphNode>("A"));
  auto *b = scene.graph().addNode(std::make_shared<PhGraphNode>("B"));
  auto *c = scene.graph().addNode(std::make_shared<PhGraphNode>("C"));
  auto *aout = a->addExecOutput("out");
  auto *bout = b->addExecOutput("out");
  auto *cin = c->addExecInput("in");

  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), aout, cin));
  commands.execute(
      std::make_unique<PhConnectGraphCommand>(&scene.graph(), bout, cin));
  EXPECT_EQ(scene.graph().connections().size(), 2u);

  commands.undo();
  ASSERT_EQ(scene.graph().connections().size(), 1u);
  EXPECT_EQ(scene.graph().connections().front()->fromPort(), aout);
}

// ============================================================================
// Dataflow execution with built-in nodes
// ============================================================================

TEST(PhGraphDataflowTest, ValueMathLogChain) {
  PhGraphScene scene;

  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  auto log = std::make_shared<PhLogNode>();
  a->setValue(2.0);
  b->setValue(3.0);
  math->setOperation(PhMathNode::Operation::Add);

  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  auto *lp = scene.graph().addNode(log);

  ASSERT_NE(scene.graph().connect(ap->outputs()[0], mp->inputs()[0]), nullptr);
  ASSERT_NE(scene.graph().connect(bp->outputs()[0], mp->inputs()[1]), nullptr);
  ASSERT_NE(scene.graph().connect(mp->outputs()[0], lp->inputs()[0]), nullptr);

  scene.graph().process();

  EXPECT_DOUBLE_EQ(math->outputs()[0]->value().toReal(), 5.0);
  EXPECT_DOUBLE_EQ(log->lastValue().toReal(), 5.0);
}

TEST(PhGraphDataflowTest, BuiltinNodeExecutionPolicies) {
  using P = PhGraphExecutionPolicy;

  expectNodePolicy<PhBoolNode>(P::OnInputChanged, "BoolNode");
  expectNodePolicy<PhMakeListNode>(P::OnInputChanged, "MakeListNode");
  expectNodePolicy<PhNumberRangeNode>(P::OnInputChanged, "NumberRangeNode");
  expectNodePolicy<PhListNode>(P::OnInputChanged, "ListNode");
  expectNodePolicy<PhCombineListsNode>(P::OnInputChanged, "CombineListsNode");
  expectNodePolicy<PhEditListNode>(P::OnInputChanged, "EditListNode");
  expectNodePolicy<PhListItemNode>(P::OnInputChanged, "ListItemNode");
  expectNodePolicy<PhFindInListNode>(P::OnInputChanged, "FindInListNode");
  expectNodePolicy<PhListStatisticsNode>(P::OnInputChanged,
                                         "ListStatisticsNode");
  expectNodePolicy<PhListFormulaNode>(P::OnInputChanged, "ListFormulaNode");
  expectNodePolicy<PhMakeDictionaryNode>(P::OnInputChanged,
                                         "MakeDictionaryNode");
  expectNodePolicy<PhDictionaryMembersNode>(P::OnInputChanged,
                                            "DictionaryMembersNode");
  expectNodePolicy<PhJsonSetNode>(P::OnInputChanged, "JsonSetNode");
  expectNodePolicy<PhMergeDictionariesNode>(P::OnInputChanged,
                                            "MergeDictionariesNode");
  expectNodePolicy<PhDictionaryToListsNode>(P::OnInputChanged,
                                            "DictionaryToListsNode");
  expectNodePolicy<PhListsToDictionaryNode>(P::OnInputChanged,
                                            "ListsToDictionaryNode");
  expectNodePolicy<PhChangeTextNode>(P::OnInputChanged, "ChangeTextNode");
  expectNodePolicy<PhTextPartNode>(P::OnInputChanged, "TextPartNode");
  expectNodePolicy<PhSplitTextNode>(P::OnInputChanged, "SplitTextNode");
  expectNodePolicy<PhJoinTextNode>(P::OnInputChanged, "JoinTextNode");
  expectNodePolicy<PhFindTextNode>(P::OnInputChanged, "FindTextNode");
  expectNodePolicy<PhReplaceTextNode>(P::OnInputChanged, "ReplaceTextNode");
  expectNodePolicy<PhMorphSnapshotsNode>(P::OnInputChanged,
                                         "MorphSnapshotsNode");
  expectNodePolicy<PhChangedNode>(P::OnInputChanged, "ChangedNode");
  expectNodePolicy<PhClampNode>(P::OnInputChanged, "ClampNode");
  expectNodePolicy<PhCompareNode>(P::OnInputChanged, "CompareNode");
  expectNodePolicy<PhCurveMapNode>(P::OnInputChanged, "CurveMapNode");
  expectNodePolicy<PhGradientMapNode>(P::OnInputChanged, "GradientMapNode");
  expectNodePolicy<PhDateTimeFromTextNode>(P::OnInputChanged,
                                           "DateTimeFromTextNode");
  expectNodePolicy<PhImageBlendNode>(P::OnInputChanged, "ImageBlendNode");
  expectNodePolicy<PhImageConvertNode>(P::OnInputChanged, "ImageConvertNode");
  expectNodePolicy<PhImageCropNode>(P::OnInputChanged, "ImageCropNode");
  expectNodePolicy<PhImageLoadNode>(P::OnInputChanged, "ImageLoadNode");
  expectNodePolicy<PhImagePreviewNode>(P::OnInputChanged, "ImagePreviewNode");
  expectNodePolicy<PhImageResizeNode>(P::OnInputChanged, "ImageResizeNode");
  expectNodePolicy<PhImageToBase64Node>(P::OnInputChanged, "ImageToBase64Node");
  expectNodePolicy<PhImageToTextureNode>(P::OnInputChanged,
                                         "ImageToTextureNode");
  expectNodePolicy<PhLerpNode>(P::OnInputChanged, "LerpNode");
  expectNodePolicy<PhLogNode>(P::OnInputChanged, "LogNode");
  expectNodePolicy<PhMapNode>(P::OnInputChanged, "MapNode");
  expectNodePolicy<PhMathNode>(P::OnInputChanged, "MathNode");
  expectNodePolicy<PhRateNode>(P::OnInputChanged, "RateNode");
  expectNodePolicy<PhSelectNode>(P::OnInputChanged, "SelectNode");
  expectNodePolicy<PhSineNode>(P::OnInputChanged, "SineNode");
  expectNodePolicy<PhSmoothNode>(P::OnInputChanged, "SmoothNode");
  expectNodePolicy<PhSpringNode>(P::OnInputChanged, "SpringNode");
  expectNodePolicy<PhValueDelayNode>(P::OnInputChanged, "ValueDelayNode");
  expectNodePolicy<PhValueNode>(P::OnInputChanged, "ValueNode");
  expectNodePolicy<PhVec2Node>(P::OnInputChanged, "Vec2Node");
  expectNodePolicy<PhVec3Node>(P::OnInputChanged, "Vec3Node");
  expectNodePolicy<PhWhenNode>(P::OnInputChanged, "WhenNode");

  expectNodePolicy<PhDebounceNode>(P::OnExecute, "DebounceNode");
  expectNodePolicy<PhDelayNode>(P::OnExecute, "DelayNode");
  expectNodePolicy<PhDoNNode>(P::OnExecute, "DoNNode");
  expectNodePolicy<PhFlipFlopNode>(P::OnExecute, "FlipFlopNode");
  expectNodePolicy<PhGateNode>(P::OnExecute, "GateNode");
  expectNodePolicy<PhHttpRequestNode>(P::OnExecute, "HttpRequestNode");
  expectNodePolicy<PhIfNode>(P::OnExecute, "IfNode");
  expectNodePolicy<PhImageSaveNode>(P::OnExecute, "ImageSaveNode");
  expectNodePolicy<PhLlmNode>(P::OnExecute, "LlmNode");
  expectNodePolicy<PhNextTickNode>(P::OnExecute, "NextTickNode");
  expectNodePolicy<PhOnceNode>(P::OnExecute, "OnceNode");
  expectNodePolicy<PhProcessNode>(P::OnExecute, "ProcessNode");
  expectNodePolicy<PhRandomNode>(P::OnExecute, "RandomNode");
  expectNodePolicy<PhSequenceNode>(P::OnExecute, "SequenceNode");
  expectNodePolicy<PhLookupNode>(P::OnExecute, "LookupNode");
  expectNodePolicy<PhSetPropertyNode>(P::OnExecute, "SetPropertyNode");
  expectNodePolicy<PhTcpClientNode>(P::OnExecute, "TcpClientNode");
  expectNodePolicy<PhTcpServerNode>(P::OnExecute, "TcpServerNode");
  expectNodePolicy<PhThrottleNode>(P::OnExecute, "ThrottleNode");
  expectNodePolicy<PhSwitchNode>(P::OnExecute, "SwitchNode");
  expectNodePolicy<PhTweenNode>(P::OnExecute, "TweenNode");
  expectNodePolicy<PhUdpSendNode>(P::OnExecute, "UdpSendNode");
  expectNodePolicy<PhWakeOnLanNode>(P::OnExecute, "WakeOnLanNode");
  expectNodePolicy<PhWebSocketClientNode>(P::OnExecute, "WebSocketClientNode");
  expectNodePolicy<PhWebSocketServerNode>(P::OnExecute, "WebSocketServerNode");

  expectNodePolicy<PhCollectNode>(P::OnExecute, "CollectNode");
  expectNodePolicy<PhCountValuesNode>(P::OnExecute, "CountValuesNode");
  expectNodePolicy<PhCounterNode>(P::OnExecute, "CounterNode");
  expectNodePolicy<PhPickNode>(P::OnExecute, "PickNode");
  expectNodePolicy<PhRandomWalkNode>(P::OnExecute, "RandomWalkNode");
  expectNodePolicy<PhStoreSnapshotNode>(P::OnExecute, "StoreSnapshotNode");
  expectNodePolicy<PhWriteTableNode>(P::OnExecute, "WriteTableNode");

  expectNodePolicy<PhManualTriggerNode>(P::Manual, "ManualTriggerNode");

  expectNodePolicy<PhAgentNode>(P::EveryFrame, "AgentNode");
  expectNodePolicy<PhComputerPowerNode>(P::EveryFrame, "ComputerPowerNode");
  expectNodePolicy<PhPerformanceNode>(P::EveryFrame, "PerformanceNode");
  expectNodePolicy<PhCallMethodNode>(P::EveryFrame, "CallMethodNode");
  expectNodePolicy<PhGetVariableNode>(P::EveryFrame, "GetVariableNode");
  expectNodePolicy<PhSetVariableNode>(P::EveryFrame, "SetVariableNode");
  expectNodePolicy<PhGoToPresetNode>(P::EveryFrame, "GoToPresetNode");
  expectNodePolicy<PhCueListNode>(P::EveryFrame, "CueListNode");
  expectNodePolicy<PhControlPanelNode>(P::EveryFrame, "ControlPanelNode");
  expectNodePolicy<PhOscQueryNode>(P::EveryFrame, "OscQueryNode");
  expectNodePolicy<PhCommentNode>(P::Manual, "CommentNode");
  expectNodePolicy<PhMorphPresetsNode>(P::OnInputChanged, "MorphPresetsNode");
  expectNodePolicy<PhDateTimeNode>(P::EveryFrame, "DateTimeNode");
  expectNodePolicy<PhGetPropertyNode>(P::EveryFrame, "GetPropertyNode");
  expectNodePolicy<PhHttpServerNode>(P::EveryFrame, "HttpServerNode");
  expectNodePolicy<PhTextureSourceNode>(P::EveryFrame, "TextureSourceNode");
  expectNodePolicy<PhTickNode>(P::EveryFrame, "TickNode");
  expectNodePolicy<PhTimeNode>(P::EveryFrame, "TimeNode");
  expectNodePolicy<PhTimerNode>(P::EveryFrame, "TimerNode");
  expectNodePolicy<PhUdpReceiveNode>(P::EveryFrame, "UdpReceiveNode");
  expectNodePolicy<PhVideoFrameNode>(P::EveryFrame, "VideoFrameNode");
}

TEST(PhGraphDataflowTest, MathOperations) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  a->setValue(10.0);
  b->setValue(4.0);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], mp->inputs()[1]);

  math->setOperation(PhMathNode::Operation::Subtract);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 6.0);

  math->setOperation(PhMathNode::Operation::Multiply);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 40.0);

  math->setOperation(PhMathNode::Operation::Divide);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 2.5);
}

TEST(PhGraphDataflowTest, ExtendedMathOperations) {
  PhMathNode math;
  auto inputs = math.inputs();
  auto outputs = math.outputs();
  ASSERT_EQ(inputs.size(), 2u);
  ASSERT_EQ(outputs.size(), 1u);

  inputs[0]->setValue(10.0);
  inputs[1]->setValue(3.0);

  math.setOperation(PhMathNode::Operation::Modulo);
  math.process();
  EXPECT_DOUBLE_EQ(outputs[0]->value().toReal(), 1.0);

  math.setOperation(PhMathNode::Operation::Power);
  math.process();
  EXPECT_DOUBLE_EQ(outputs[0]->value().toReal(), 1000.0);

  math.setOperation(PhMathNode::Operation::Min);
  math.process();
  EXPECT_DOUBLE_EQ(outputs[0]->value().toReal(), 3.0);

  math.setOperation(PhMathNode::Operation::Max);
  math.process();
  EXPECT_DOUBLE_EQ(outputs[0]->value().toReal(), 10.0);
}

TEST(PhGraphDataflowTest, RunsOnSceneUpdateWhileRunning) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  a->setValue(2.0);
  b->setValue(3.0);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], mp->inputs()[1]);

  // Stopped: update() is a no-op, so no evaluation happens.
  scene.update(0.016);
  EXPECT_FALSE(math->outputs()[0]->value().isValid());

  // Running: the loop update drives dataflow without an explicit process().
  scene.start();
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(math->outputs()[0]->value().toReal(), 5.0);

  // Live edits flow on the next update.
  a->setValue(10.0);
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(math->outputs()[0]->value().toReal(), 13.0);

  scene.stop();
}

TEST(PhGraphDataflowTest, RestartAfterStop) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  a->setValue(2.0);
  b->setValue(3.0);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *mp = scene.graph().addNode(math);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], mp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 5.0);

  scene.stop();
  EXPECT_FALSE(scene.isRunning());

  // Re-start must work and evaluate again with fresh values.
  a->setValue(20.0);
  scene.start();
  EXPECT_TRUE(scene.isRunning());
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 23.0);
  scene.stop();
}

TEST(PhObjectRegistryTest, ResolveById) {
  auto obj = std::make_shared<PhLayer>("Target");
  EXPECT_EQ(PhObjectRegistry::find(obj->id()).get(), obj.get());

  const std::string oldId = obj->id();
  obj->setId("custom-id");
  EXPECT_EQ(PhObjectRegistry::find("custom-id").get(), obj.get());
  EXPECT_EQ(PhObjectRegistry::find(oldId).get(), nullptr); // re-keyed

  const std::string id = obj->id();
  obj.reset();
  EXPECT_EQ(PhObjectRegistry::find(id).get(),
            nullptr); // unregistered on destroy
}

TEST(PhGraphDataflowTest, SetPropertyOnExternalObject) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhSceneComposite>();
  auto *target =
      targetScene->rootLayer()->addChild(std::make_unique<PhLayer>("Player"));
  ASSERT_TRUE(server->registerScene("target-2d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);
  EXPECT_FLOAT_EQ(target->rotation(), 0.0f);

  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto value = std::make_shared<PhValueNode>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  value->setValue(45.0);
  setter->setTargetId(target->id());
  setter->setProperty("rotation");

  auto *tp = scene.graph().addNode(tick);
  auto *vp = scene.graph().addNode(value);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(vp->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  scene.stop();
  targetRuntime->update();
  EXPECT_FLOAT_EQ(target->rotation(), 45.0f); // graph drove another scene
  ASSERT_GT(sp->outputs().size(), 2u);
  EXPECT_TRUE(sp->outputs()[0]->value().toBool());
  EXPECT_EQ(sp->outputs()[1]->value().toInteger(), 1);
  EXPECT_FALSE(sp->outputs()[2]->value().isValid());
}

TEST(PhGraphDataflowTest, SetPropertyPostsToThreadedTargetRuntime) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhSceneComposite>();
  auto *target =
      targetScene->rootLayer()->addChild(std::make_unique<PhLayer>("Player"));
  const std::string targetId = target->id();
  ASSERT_TRUE(server->registerScene("threaded-target-2d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);
  targetRuntime->setThreaded(true);
  targetRuntime->start();

  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto value = std::make_shared<PhValueNode>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  value->setValue(90.0);
  setter->setTargetId(targetId);
  setter->setProperty("rotation");

  auto *tp = scene.graph().addNode(tick);
  auto *vp = scene.graph().addNode(value);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(vp->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  scene.stop();

  auto observed = std::make_shared<std::promise<float>>();
  auto future = observed->get_future();
  targetRuntime->postTask([observed, targetId](PhScene &runtimeScene) {
    float rotation = -1.0f;
    for (auto *object : runtimeScene.collectObjects()) {
      auto *node = dynamic_cast<PhLayer *>(object);
      if (node && node->id() == targetId) {
        rotation = node->rotation();
        break;
      }
    }
    observed->set_value(rotation);
  });

  const auto status = future.wait_for(std::chrono::seconds(2));
  targetRuntime->stop();
  targetRuntime->setThreaded(false);
  ASSERT_EQ(status, std::future_status::ready);
  EXPECT_FLOAT_EQ(future.get(), 90.0f);
  ASSERT_GT(sp->outputs().size(), 2u);
  EXPECT_TRUE(sp->outputs()[0]->value().toBool());
  EXPECT_EQ(sp->outputs()[1]->value().toInteger(), 1);
  EXPECT_FALSE(sp->outputs()[2]->value().isValid());
}

TEST(PhGraphDataflowTest, GetPropertyReadsThreadedTargetRuntimeMirror) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhSceneComposite>();
  auto *source =
      targetScene->rootLayer()->addChild(std::make_unique<PhLayer>("Source"));
  source->setRotation(30.0f);
  ASSERT_TRUE(server->registerScene("threaded-source-2d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);
  targetRuntime->setThreaded(true);
  targetRuntime->start();

  PhGraphScene scene;
  auto getter = std::make_shared<PhGetPropertyNode>();
  getter->setTargetId(source->id());
  getter->setProperty("rotation");
  auto *gp = scene.graph().addNode(getter);

  scene.graph().process();
  targetRuntime->stop();
  targetRuntime->setThreaded(false);

  ASSERT_FALSE(gp->outputs().empty());
  ASSERT_TRUE(gp->outputs()[0]->value().isValid());
  EXPECT_FLOAT_EQ(gp->outputs()[0]->value().toReal(), 30.0f);
}

TEST(PhGraphDataflowTest, GetPropertyBridgesObjects) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhSceneComposite>();
  auto *source =
      targetScene->rootLayer()->addChild(std::make_unique<PhLayer>("Source"));
  auto *dest =
      targetScene->rootLayer()->addChild(std::make_unique<PhLayer>("Dest"));
  ASSERT_TRUE(server->registerScene("bridge-2d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);
  source->setRotation(30.0f);

  PhGraphScene scene;
  auto getter = std::make_shared<PhGetPropertyNode>();
  auto tick = std::make_shared<PhTickNode>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  getter->setTargetId(source->id());
  getter->setProperty("rotation");
  setter->setTargetId(dest->id());
  setter->setProperty("rotation");

  auto *gp = scene.graph().addNode(getter);
  auto *tp = scene.graph().addNode(tick);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(gp->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  targetRuntime->update();
  EXPECT_FLOAT_EQ(dest->rotation(), 30.0f);

  // Live: changing the source propagates on the next evaluation.
  source->setRotation(75.0f);
  scene.update(0.016);
  scene.stop();
  targetRuntime->update();
  EXPECT_FLOAT_EQ(dest->rotation(), 75.0f);
}

TEST(PhGraphDataflowTest, SetVectorPropertyViaVec3Node) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhScene3d>();
  auto *target =
      targetScene->rootNode()->addChild(std::make_unique<PhNode3d>("Obj"));
  ASSERT_TRUE(server->registerScene("target-3d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);

  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto x = std::make_shared<PhValueNode>();
  auto y = std::make_shared<PhValueNode>();
  auto z = std::make_shared<PhValueNode>();
  auto vec = std::make_shared<PhVec3Node>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  x->setValue(2.0);
  y->setValue(3.0);
  z->setValue(4.0);
  setter->setTargetId(target->id());
  setter->setProperty("scale");

  auto *tp = scene.graph().addNode(tick);
  auto *xp = scene.graph().addNode(x);
  auto *yp = scene.graph().addNode(y);
  auto *zp = scene.graph().addNode(z);
  auto *vp = scene.graph().addNode(vec);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(xp->outputs()[0], vp->inputs()[0]);
  scene.graph().connect(yp->outputs()[0], vp->inputs()[1]);
  scene.graph().connect(zp->outputs()[0], vp->inputs()[2]);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(vp->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  scene.stop();
  targetRuntime->update();

  EXPECT_FLOAT_EQ(target->transform().scale().x(), 2.0f);
  EXPECT_FLOAT_EQ(target->transform().scale().y(), 3.0f);
  EXPECT_FLOAT_EQ(target->transform().scale().z(), 4.0f);
}

// A reference travels through the graph as its id, and Set Property turns it
// back into the asset -- the same resolution a scene file and MCP use. Before,
// the id arrived at a reference property as text and nothing was assigned.
TEST(PhGraphDataflowTest, SetPropertyWritesTheAssetTheAssetNodeNames) {
  auto *server = installSceneServerForGraphTest();
  auto targetScene = std::make_shared<PhSceneComposite>();
  auto *layer = targetScene->rootLayer()->createChild("Layer");
  auto *player = static_cast<PhMediaPlayerLayerComponent *>(
      layer->createComponent("MediaPlayerLayerComponent"));
  ASSERT_NE(player, nullptr);
  ASSERT_TRUE(server->registerScene("asset-target-2d", targetScene));
  auto targetRuntime = server->findRuntimeForSceneId(targetScene->id());
  ASSERT_TRUE(targetRuntime);

  auto movie = std::make_shared<PhMovieResource>();

  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto asset = std::make_shared<PhAssetNode>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  asset->setAsset(std::static_pointer_cast<PhResource>(movie));
  setter->setTargetId(player->id());
  setter->setProperty("source");

  auto *tp = scene.graph().addNode(tick);
  auto *ap = scene.graph().addNode(asset);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(ap->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  scene.stop();
  targetRuntime->update();

  EXPECT_EQ(ap->outputs()[0]->value().toString(), movie->id());
  EXPECT_EQ(player->source().get(), movie.get());
}

// What does not resolve, or is not what the property holds, leaves it alone.
// Storing an empty reference instead would turn a typo into a blank screen.
TEST(PhGraphDataflowTest, AReferenceByIdIsCheckedBeforeItIsWritten) {
  PhSceneComposite scene;
  auto *layer = scene.rootLayer()->createChild("Layer");
  auto *player = static_cast<PhMediaPlayerLayerComponent *>(
      layer->createComponent("MediaPlayerLayerComponent"));
  ASSERT_NE(player, nullptr);
  auto movie = std::make_shared<PhMovieResource>();

  PhPropertyEditSession::applyDirect(player, "source", PhVariant(movie->id()));
  ASSERT_EQ(player->source().get(), movie.get());

  PhPropertyEditSession::applyDirect(player, "source",
                                     PhVariant(std::string("no-such-id")));
  EXPECT_EQ(player->source().get(), movie.get());
  PhPropertyEditSession::applyDirect(player, "source",
                                     PhVariant(layer->id())); // a node
  EXPECT_EQ(player->source().get(), movie.get());

  // The empty id is the empty reference: how a source is cleared.
  PhPropertyEditSession::applyDirect(player, "source",
                                     PhVariant(std::string()));
  EXPECT_EQ(player->source().get(), nullptr);
}

TEST(PhGraphDataflowTest, SetPropertyFailedExecPulsesWhenTargetMissing) {
  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto value = std::make_shared<PhValueNode>();
  auto setter = std::make_shared<PhSetPropertyNode>();
  value->setValue(123.0);
  setter->setTargetId("missing-object");
  setter->setProperty("rotation");

  auto *tp = scene.graph().addNode(tick);
  auto *vp = scene.graph().addNode(value);
  auto *sp = scene.graph().addNode(setter);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);
  scene.graph().connect(vp->outputs()[0], sp->inputs()[1]);

  scene.start();
  scene.update(0.016);
  scene.stop();

  ASSERT_GT(sp->outputs().size(), 2u);
  EXPECT_FALSE(sp->outputs()[0]->value().toBool());
  EXPECT_EQ(sp->outputs()[1]->value().toInteger(), 0);
  EXPECT_EQ(sp->outputs()[2]->value().toInteger(), 1);
}

TEST(PhGraphDataflowTest, SelectAndMapNodes) {
  PhGraphScene scene;
  // Compare(10 > 3) -> Select(cond, a=100, b=200) ; Map(0.5 in [0,1]->[0,10])
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto cmp = std::make_shared<PhCompareNode>();
  auto selA = std::make_shared<PhValueNode>();
  auto selB = std::make_shared<PhValueNode>();
  auto sel = std::make_shared<PhSelectNode>();
  auto src = std::make_shared<PhValueNode>();
  auto map = std::make_shared<PhMapNode>();

  a->setValue(10.0);
  b->setValue(3.0);
  cmp->setOperation(PhCompareNode::Operation::Greater);
  selA->setValue(100.0);
  selB->setValue(200.0);
  src->setValue(0.5);
  map->setInMin(0.0);
  map->setInMax(1.0);
  map->setOutMin(0.0);
  map->setOutMax(10.0);

  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *cp = scene.graph().addNode(cmp);
  auto *sap = scene.graph().addNode(selA);
  auto *sbp = scene.graph().addNode(selB);
  auto *selp = scene.graph().addNode(sel);
  auto *srcp = scene.graph().addNode(src);
  auto *mapp = scene.graph().addNode(map);

  scene.graph().connect(ap->outputs()[0], cp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], cp->inputs()[1]);
  scene.graph().connect(cp->outputs()[0], selp->inputs()[0]);
  scene.graph().connect(sap->outputs()[0], selp->inputs()[1]);
  scene.graph().connect(sbp->outputs()[0], selp->inputs()[2]);
  scene.graph().connect(srcp->outputs()[0], mapp->inputs()[0]);

  scene.graph().process();
  EXPECT_DOUBLE_EQ(selp->outputs()[0]->value().toReal(), 100.0); // 10>3 -> a
  EXPECT_DOUBLE_EQ(mapp->outputs()[0]->value().toReal(), 5.0);   // 0.5 -> 5
}

TEST(PhGraphDataflowTest, ClampLerpCompareNodes) {
  PhGraphScene scene;
  auto src = std::make_shared<PhValueNode>();
  auto clamp = std::make_shared<PhClampNode>();
  auto lerp = std::make_shared<PhLerpNode>();
  auto cmp = std::make_shared<PhCompareNode>();
  auto a = std::make_shared<PhValueNode>();
  auto b = std::make_shared<PhValueNode>();
  auto t = std::make_shared<PhValueNode>();

  src->setValue(5.0);
  clamp->setMinValue(0.0);
  clamp->setMaxValue(1.0);
  a->setValue(10.0);
  b->setValue(20.0);
  t->setValue(0.25);
  cmp->setOperation(PhCompareNode::Operation::Greater);

  auto *srcp = scene.graph().addNode(src);
  auto *clampp = scene.graph().addNode(clamp);
  auto *lerpp = scene.graph().addNode(lerp);
  auto *cmpp = scene.graph().addNode(cmp);
  auto *ap = scene.graph().addNode(a);
  auto *bp = scene.graph().addNode(b);
  auto *tp = scene.graph().addNode(t);

  scene.graph().connect(srcp->outputs()[0], clampp->inputs()[0]);
  scene.graph().connect(ap->outputs()[0], lerpp->inputs()[0]);
  scene.graph().connect(bp->outputs()[0], lerpp->inputs()[1]);
  scene.graph().connect(tp->outputs()[0], lerpp->inputs()[2]);
  scene.graph().connect(ap->outputs()[0], cmpp->inputs()[0]); // 10
  scene.graph().connect(tp->outputs()[0], cmpp->inputs()[1]); // 0.25

  scene.graph().process();

  EXPECT_DOUBLE_EQ(clampp->outputs()[0]->value().toReal(),
                   1.0); // clamp(5,0,1)
  EXPECT_DOUBLE_EQ(lerpp->outputs()[0]->value().toReal(),
                   12.5);                            // 10+(20-10)*0.25
  EXPECT_TRUE(cmpp->outputs()[0]->value().toBool()); // 10 > 0.25
}

TEST(PhGraphDataflowTest, CompareNodeApproximateOperations) {
  PhCompareNode cmp;
  auto inputs = cmp.inputs();
  auto outputs = cmp.outputs();
  ASSERT_EQ(inputs.size(), 2u);
  ASSERT_EQ(outputs.size(), 1u);

  inputs[0]->setValue(1.0);
  inputs[1]->setValue(1.04);
  cmp.setEpsilon(0.05);

  cmp.setOperation(PhCompareNode::Operation::ApproximatelyEqual);
  cmp.process();
  EXPECT_TRUE(outputs[0]->value().toBool());

  cmp.setOperation(PhCompareNode::Operation::ApproximatelyNotEqual);
  cmp.process();
  EXPECT_FALSE(outputs[0]->value().toBool());

  cmp.setEpsilon(0.01);
  cmp.process();
  EXPECT_TRUE(outputs[0]->value().toBool());
}

// Text on either side compares as text. A tag's UID is text, and "which card
// is this" is an equality between two of them.
TEST(PhGraphDataflowTest, CompareNodeComparesText) {
  PhCompareNode cmp;
  auto inputs = cmp.inputs();
  auto outputs = cmp.outputs();

  inputs[0]->setValue(PhVariant(std::string("04A1B2C3")));
  inputs[1]->setValue(PhVariant(std::string("04A1B2C3")));
  cmp.setOperation(PhCompareNode::Operation::Equal);
  cmp.process();
  EXPECT_TRUE(outputs[0]->value().toBool());

  inputs[1]->setValue(PhVariant(std::string("04A1B2C4")));
  cmp.process();
  EXPECT_FALSE(outputs[0]->value().toBool());
  cmp.setOperation(PhCompareNode::Operation::Less);
  cmp.process();
  EXPECT_TRUE(outputs[0]->value().toBool()) << "by character code";

  // A number against text is its shortest form: 1 is "1", not "1.000000".
  inputs[0]->setValue(PhVariant(std::string("1")));
  inputs[1]->setValue(1.0);
  cmp.setOperation(PhCompareNode::Operation::Equal);
  cmp.process();
  EXPECT_TRUE(outputs[0]->value().toBool());

  // No tolerance to apply to text: approximate is exact.
  inputs[1]->setValue(PhVariant(std::string("1.0")));
  cmp.setOperation(PhCompareNode::Operation::ApproximatelyEqual);
  cmp.process();
  EXPECT_FALSE(outputs[0]->value().toBool());
}

TEST(PhGraphDataflowTest, TextNodeEmitsItsText) {
  PhTextNode text;
  text.setText("hello");
  text.process();
  EXPECT_EQ(text.outputs()[0]->value().toString(), "hello");
}

// Each pulse on `in` answers the key that is there at the time -- the same
// card twice is two answers -- and what is not in the table goes to notFound
// with the fallback.
TEST(PhGraphDataflowTest, LookupNodeAnswersEachPulse) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto key = std::make_shared<PhTextNode>();
  auto lookup = std::make_shared<PhLookupNode>();
  auto found = std::make_shared<ExecCountingGraphNode>();
  auto notFound = std::make_shared<ExecCountingGraphNode>();
  found->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  notFound->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  lookup->setTable({{"04A1B2C3", "0"}, {"012E4CD8", "1"}});
  lookup->setFallback("-1");

  auto *tp = static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *kp = static_cast<PhTextNode *>(scene.graph().addNode(key));
  auto *lp = scene.graph().addNode(lookup);
  auto *fp = static_cast<ExecCountingGraphNode *>(scene.graph().addNode(found));
  auto *np =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(notFound));
  ASSERT_NE(scene.graph().connect(tp->outputs()[0], lp->findInput("in")),
            nullptr);
  ASSERT_NE(scene.graph().connect(kp->outputs()[0], lp->findInput("key")),
            nullptr);
  ASSERT_NE(scene.graph().connect(lp->findOutput("found"), fp->inputs()[0]),
            nullptr);
  ASSERT_NE(scene.graph().connect(lp->findOutput("notFound"), np->inputs()[0]),
            nullptr);

  scene.start();
  kp->setText("012E4CD8");
  scene.graph().processNode(kp);
  scene.graph().processNode(tp);
  EXPECT_EQ(lp->findOutput("value")->value().toString(), "1");
  EXPECT_TRUE(lp->findOutput("matched")->value().toBool());
  EXPECT_EQ(fp->processCount, 1);

  scene.graph().processNode(tp); // the same key again
  EXPECT_EQ(fp->processCount, 2);

  kp->setText("FFFFFFFF");
  scene.graph().processNode(kp);
  scene.graph().processNode(tp);
  EXPECT_EQ(lp->findOutput("value")->value().toString(), "-1");
  EXPECT_FALSE(lp->findOutput("matched")->value().toBool());
  EXPECT_EQ(np->processCount, 1);
  EXPECT_EQ(fp->processCount, 2);
  scene.stop();
}

// What a script's dict or a JSON object is by the time it reaches a property:
// a map of loose values. It fills the table. Before, the setter was not called
// at all and the write still reported success -- an empty table.
TEST(PhGraphDataflowTest, ALooseMapFillsTheLookupTable) {
  PhLookupNode lookup;
  auto loose = std::make_shared<std::map<std::string, PhVariant>>(
      std::map<std::string, PhVariant>{
          {"9BD6C8CA", PhVariant(std::string("0"))},
          {"9B77C3CA", PhVariant(std::string("1"))}});
  ASSERT_TRUE(lookup.setProperty("table", PhVariant(loose)));
  const std::map<std::string, std::string> expected{{"9BD6C8CA", "0"},
                                                    {"9B77C3CA", "1"}};
  EXPECT_EQ(lookup.table(), expected);

  // Half a map is not a map: an element of the wrong kind leaves it alone.
  auto wrong = std::make_shared<std::map<std::string, PhVariant>>(
      std::map<std::string, PhVariant>{{"X", PhVariant(1.5)}});
  EXPECT_THROW(lookup.setProperty("table", PhVariant(wrong)),
               std::runtime_error);
  EXPECT_EQ(lookup.table(), expected);
}

// What a lookup table gives a property is text; the property says what its
// text means. A number that is not one leaves the property alone.
TEST(PhGraphDataflowTest, TextBecomesTheNumberAPropertyHolds) {
  PhSceneComposite scene;
  auto *node = scene.rootLayer()->createChild("Layer");
  PhPropertyEditSession::applyDirect(node, "opacity",
                                     PhVariant(std::string("0.25")));
  EXPECT_FLOAT_EQ(node->opacity(), 0.25f);
  PhPropertyEditSession::applyDirect(node, "opacity",
                                     PhVariant(std::string("half")));
  EXPECT_FLOAT_EQ(node->opacity(), 0.25f);
  PhPropertyEditSession::applyDirect(node, "active",
                                     PhVariant(std::string("false")));
  EXPECT_FALSE(node->isActive());
}

// A colour arrives as #rrggbb: what a script or a lookup sends a Color Mask.
TEST(PhGraphDataflowTest, TextBecomesTheColourAPropertyHolds) {
  PhLightComponent3d light;
  PhPropertyEditSession::applyDirect(&light, "color",
                                     PhVariant(std::string("#0062ff")));
  EXPECT_EQ(light.color().toHex(false), "#0062FF");
  PhPropertyEditSession::applyDirect(&light, "color",
                                     PhVariant(std::string("blue")));
  EXPECT_EQ(light.color().toHex(false), "#0062FF") << "not a colour: kept";
}

TEST(PhGraphDataflowTest, BoolNodeOperations) {
  PhBoolNode logic;
  auto inputs = logic.inputs();
  auto outputs = logic.outputs();
  ASSERT_EQ(inputs.size(), 2u);
  ASSERT_EQ(outputs.size(), 1u);

  inputs[0]->setValue(true);
  inputs[1]->setValue(false);

  logic.setOperation(PhBoolNode::Operation::And);
  logic.process();
  EXPECT_FALSE(outputs[0]->value().toBool());

  logic.setOperation(PhBoolNode::Operation::Or);
  logic.process();
  EXPECT_TRUE(outputs[0]->value().toBool());

  logic.setOperation(PhBoolNode::Operation::Xor);
  logic.process();
  EXPECT_TRUE(outputs[0]->value().toBool());

  logic.setOperation(PhBoolNode::Operation::Not);
  logic.process();
  EXPECT_FALSE(outputs[0]->value().toBool());
}

TEST(PhGraphDataflowTest, TimeSineChain) {
  PhGraphScene scene;
  auto t = std::make_shared<PhTimeNode>();
  auto s = std::make_shared<PhSineNode>();
  s->setAmplitude(2.0);
  s->setFrequency(1.0);
  auto *tp = scene.graph().addNode(t);
  auto *sp = scene.graph().addNode(s);
  scene.graph().connect(tp->outputs()[0], sp->inputs()[0]);

  scene.start(); // onStart resets time to 0
  scene.update(0.5);
  EXPECT_DOUBLE_EQ(t->time(), 0.5);
  EXPECT_NEAR(sp->outputs()[0]->value().toReal(), 2.0 * std::sin(0.5), 1e-9);

  scene.update(0.5);
  EXPECT_DOUBLE_EQ(t->time(), 1.0);
  EXPECT_NEAR(sp->outputs()[0]->value().toReal(), 2.0 * std::sin(1.0), 1e-9);
  scene.stop();
}

TEST(PhGraphDataflowTest, OnInputChangedSkipsUnchangedInputs) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto counter = std::make_shared<CountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  value->setValue(1.0);

  auto *vp = scene.graph().addNode(value);
  auto *cp = static_cast<CountingGraphNode *>(scene.graph().addNode(counter));
  scene.graph().connect(vp->outputs()[0], cp->inputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(cp->processCount, 1);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 1.0);

  scene.update(0.016);
  EXPECT_EQ(cp->processCount, 1);

  value->setValue(2.0);
  scene.update(0.016);
  EXPECT_EQ(cp->processCount, 2);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 2.0);
  scene.stop();
}

TEST(PhGraphDataflowTest, OnInputChangedRunsOnceOnFirstObservation) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto counter = std::make_shared<CountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  EXPECT_EQ(value->executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);

  auto *vp = scene.graph().addNode(value);
  auto *cp = static_cast<CountingGraphNode *>(scene.graph().addNode(counter));
  scene.graph().connect(vp->outputs()[0], cp->inputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(cp->processCount, 1);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 0.0);

  scene.update(0.016);
  EXPECT_EQ(cp->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, OnInputChangedTracksNodePropertyChanges) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto clamp = std::make_shared<PhClampNode>();
  value->setValue(5.0);
  clamp->setMinValue(0.0);
  clamp->setMaxValue(10.0);
  EXPECT_EQ(clamp->executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);

  auto *vp = scene.graph().addNode(value);
  auto *cp = static_cast<PhClampNode *>(scene.graph().addNode(clamp));
  scene.graph().connect(vp->outputs()[0], cp->inputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 5.0);

  scene.update(0.016);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 5.0);

  clamp->setMaxValue(3.0);
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 3.0);
  scene.stop();
}

TEST(PhGraphDataflowTest, TickExecRunsOnExecuteNode) {
  PhGraphScene scene;
  auto tick = std::make_shared<PhTickNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *tp = static_cast<PhTickNode *>(scene.graph().addNode(tick));
  auto *cp =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  scene.graph().connect(tp->outputs()[0], cp->inputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(tp->tickCount(), 1u);
  EXPECT_EQ(cp->processCount, 1);

  scene.update(0.016);
  EXPECT_EQ(tp->tickCount(), 2u);
  EXPECT_EQ(cp->processCount, 2);
  EXPECT_DOUBLE_EQ(cp->outputs()[0]->value().toReal(), 2.0);
  scene.stop();
}

TEST(PhGraphDataflowTest, TimerExecRunsOnInterval) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  timer->setIntervalSeconds(0.5);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *tp = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *cp =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  scene.graph().connect(tp->outputs()[0], cp->inputs()[0]);

  scene.start();
  scene.update(0.25);
  EXPECT_EQ(tp->tickCount(), 0u);
  EXPECT_EQ(cp->processCount, 0);

  scene.update(0.25);
  EXPECT_EQ(tp->tickCount(), 1u);
  EXPECT_EQ(cp->processCount, 1);

  scene.update(0.49);
  EXPECT_EQ(tp->tickCount(), 1u);
  EXPECT_EQ(cp->processCount, 1);

  scene.update(0.01);
  EXPECT_EQ(tp->tickCount(), 2u);
  EXPECT_EQ(cp->processCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, AFiredOneShotTimerRepeatsWhenToldTo) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  timer->setIntervalSeconds(0.5);
  timer->setRepeat(false);
  auto *tp = static_cast<PhTimerNode *>(scene.graph().addNode(timer));

  scene.start();
  scene.update(0.5);
  scene.update(0.5);
  EXPECT_EQ(tp->tickCount(), 1u) << "a one-shot fires once";

  tp->setRepeat(true);
  scene.update(0.5);
  EXPECT_EQ(tp->tickCount(), 2u) << "and goes on once it repeats";
  scene.update(0.5);
  EXPECT_EQ(tp->tickCount(), 3u);
  scene.stop();
}

// Restart counts the interval again from now: an idle timer that someone
// speaking puts back, or a one-shot used as a delay.
TEST(PhGraphDataflowTest, ATimerRestartsWhenTold) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  timer->setIntervalSeconds(1.0);
  timer->setRepeat(false);
  auto *tp = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto restart = [&] {
    auto *port = tp->findInput("restart");
    port->receivePulse();
  };

  scene.start();
  scene.update(0.75);
  restart();
  scene.update(0.5);
  EXPECT_EQ(tp->tickCount(), 0u) << "counting from the restart";
  scene.update(0.5);
  EXPECT_EQ(tp->tickCount(), 1u);

  scene.update(2.0);
  EXPECT_EQ(tp->tickCount(), 1u) << "a one-shot fires once";
  restart();
  scene.update(1.0);
  EXPECT_EQ(tp->tickCount(), 2u) << "and once more after a restart";
  scene.stop();
}

// A shorter interval, or a long frame, makes one tick rather than a burst
// of them on the frames after.
TEST(PhGraphDataflowTest, ATimerBehindTicksOnce) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  timer->setIntervalSeconds(10.0);
  auto *tp = static_cast<PhTimerNode *>(scene.graph().addNode(timer));

  scene.start();
  scene.update(8.0);
  tp->setIntervalSeconds(1.0);
  for (int i = 0; i < 5; ++i)
    scene.update(0.01);
  EXPECT_EQ(tp->tickCount(), 1u);
  scene.update(1.0);
  EXPECT_EQ(tp->tickCount(), 2u) << "and keeps the new interval after";
  scene.stop();
}

TEST(PhGraphDataflowTest, ExecSelfLoopDefersToNextTick) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto loop = std::make_shared<LimitedExecLoopNode>();
  timer->setIntervalSeconds(0.0);
  timer->setRepeat(false);

  auto *timerPtr = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *loopPtr =
      static_cast<LimitedExecLoopNode *>(scene.graph().addNode(loop));
  ASSERT_NE(scene.graph().connect(timerPtr->outputs()[0], loopPtr->inputs()[0]),
            nullptr);
  ASSERT_NE(scene.graph().connect(loopPtr->outputs()[0], loopPtr->inputs()[0]),
            nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(loopPtr->processCount, 1);

  scene.update(0.016);
  EXPECT_EQ(loopPtr->processCount, 2);

  scene.update(0.016);
  EXPECT_EQ(loopPtr->processCount, 3);

  scene.update(0.016);
  EXPECT_EQ(loopPtr->processCount, 3);
  scene.stop();
}

TEST(PhGraphDataflowTest, APulseReachesEveryFrameNodesInItsOwnStep) {
  PhGraphScene scene;
  auto *before = static_cast<EveryFramePulseNode *>(
      scene.graph().addNode(std::make_shared<EveryFramePulseNode>()));
  auto *source = static_cast<EveryFramePulserNode *>(
      scene.graph().addNode(std::make_shared<EveryFramePulserNode>()));
  auto *after = static_cast<EveryFramePulseNode *>(
      scene.graph().addNode(std::make_shared<EveryFramePulseNode>()));
  // before runs ahead of the source, after behind it.
  ASSERT_NE(scene.graph().connect(before->findOutput("order"),
                                  source->findInput("after")),
            nullptr);
  ASSERT_NE(scene.graph().connect(source->findOutput("order"),
                                  after->findInput("after")),
            nullptr);
  ASSERT_NE(
      scene.graph().connect(source->findOutput("out"), before->findInput("in")),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(source->findOutput("out"), after->findInput("in")),
      nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(before->pulseCount, 1);
  EXPECT_EQ(after->pulseCount, 1);

  scene.update(0.016);
  EXPECT_EQ(before->pulseCount, 2);
  EXPECT_EQ(after->pulseCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, ManualProcessNodePullsDataInputs) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto counter = std::make_shared<CountingGraphNode>();
  value->setValue(7.0);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::Manual);

  auto *valuePtr = scene.graph().addNode(value);
  auto *counterPtr =
      static_cast<CountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(valuePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.graph().processNode(counterPtr);
  EXPECT_EQ(counterPtr->processCount, 1);
  EXPECT_DOUBLE_EQ(counterPtr->outputs()[0]->value().toReal(), 7.0);
  scene.stop();
}

TEST(PhGraphDataflowTest, ManualProcessNodePropagatesExecOutputs) {
  PhGraphScene scene;
  auto source = std::make_shared<ManualExecSourceNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *sourcePtr =
      static_cast<ManualExecSourceNode *>(scene.graph().addNode(source));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(sourcePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(sourcePtr->processCount, 0);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.graph().processNode(sourcePtr);
  EXPECT_EQ(sourcePtr->processCount, 1);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

// trigger() reached from outside the graph's run -- a remote tool, the
// console -- sends the pulse on at once, the way the Trigger button does. A
// Manual Trigger is never run by the graph on its own, so a pulse left on its
// pin for the next frame would never be picked up.
TEST(PhGraphDataflowTest, TriggerFromOutsideReachesWhatIsWired) {
  PhGraphScene scene;
  auto *trigger = static_cast<PhManualTriggerNode *>(
      scene.graph().addNode(std::make_shared<PhManualTriggerNode>()));
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(trigger->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  EXPECT_TRUE(trigger->trigger("fired")); // graph not even started
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.start();
  scene.update(0.016);
  EXPECT_EQ(counterPtr->processCount, 1) << "sent once, not again next frame";
  EXPECT_TRUE(trigger->trigger("fired"));
  EXPECT_EQ(counterPtr->processCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, ManualTriggerNodePulsesOnDemand) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(triggerPtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(triggerPtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);

  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(triggerPtr->pulseCount(), 2u);
  EXPECT_EQ(counterPtr->processCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, IfNodeBranchesExecByCondition) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto branch = std::make_shared<PhIfNode>();
  auto trueCounter = std::make_shared<ExecCountingGraphNode>();
  auto falseCounter = std::make_shared<ExecCountingGraphNode>();
  trueCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  falseCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *branchPtr = static_cast<PhIfNode *>(scene.graph().addNode(branch));
  auto *truePtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(trueCounter));
  auto *falsePtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(falseCounter));

  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], branchPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(branchPtr->outputs()[0], truePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(branchPtr->outputs()[1], falsePtr->inputs()[0]),
      nullptr);

  scene.start();
  branchPtr->inputs()[1]->setValue(true);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(branchPtr->trueCount(), 1u);
  EXPECT_EQ(branchPtr->falseCount(), 0u);
  EXPECT_EQ(truePtr->processCount, 1);
  EXPECT_EQ(falsePtr->processCount, 0);

  branchPtr->inputs()[1]->setValue(false);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(branchPtr->trueCount(), 1u);
  EXPECT_EQ(branchPtr->falseCount(), 1u);
  EXPECT_EQ(truePtr->processCount, 1);
  EXPECT_EQ(falsePtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, GateNodeBlocksOrPassesExec) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto gate = std::make_shared<PhGateNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *gatePtr = static_cast<PhGateNode *>(scene.graph().addNode(gate));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], gatePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(gatePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  gatePtr->inputs()[1]->setValue(false);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(gatePtr->blockedCount(), 1u);
  EXPECT_EQ(gatePtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  gatePtr->inputs()[1]->setValue(true);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(gatePtr->blockedCount(), 1u);
  EXPECT_EQ(gatePtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, SequenceNodePulsesBothOutputs) {
  PhGraphScene scene;
  std::vector<int> order;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto sequence = std::make_shared<PhSequenceNode>();
  auto first = std::make_shared<ProcessOrderNode>();
  auto second = std::make_shared<ProcessOrderNode>();
  first->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  first->sink = &order;
  first->tag = 1;
  first->addExecInput("in");
  second->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  second->sink = &order;
  second->tag = 2;
  second->addExecInput("in");

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *sequencePtr =
      static_cast<PhSequenceNode *>(scene.graph().addNode(sequence));
  auto *firstPtr =
      static_cast<ProcessOrderNode *>(scene.graph().addNode(first));
  auto *secondPtr =
      static_cast<ProcessOrderNode *>(scene.graph().addNode(second));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], sequencePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(sequencePtr->outputs()[0], firstPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(sequencePtr->outputs()[1], secondPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(sequencePtr->pulseCount(), 1u);
  EXPECT_EQ(order, std::vector<int>({1, 2}));
  scene.stop();
}

TEST(PhGraphDataflowTest, OnceNodeBlocksUntilReset) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto reset = std::make_shared<PhManualTriggerNode>();
  auto once = std::make_shared<PhOnceNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *resetPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(reset));
  auto *oncePtr = static_cast<PhOnceNode *>(scene.graph().addNode(once));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], oncePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(scene.graph().connect(resetPtr->outputs()[0], oncePtr->inputs()[1]),
            nullptr);
  ASSERT_NE(
      scene.graph().connect(oncePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(oncePtr->pulseCount(), 1u);
  EXPECT_EQ(oncePtr->blockedCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);

  scene.graph().processNode(resetPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(oncePtr->resetCount(), 1u);
  EXPECT_EQ(oncePtr->pulseCount(), 2u);
  EXPECT_EQ(counterPtr->processCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, DoNNodeLimitsExecUntilReset) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto reset = std::make_shared<PhManualTriggerNode>();
  auto doN = std::make_shared<PhDoNNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *resetPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(reset));
  auto *doNPtr = static_cast<PhDoNNode *>(scene.graph().addNode(doN));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  doNPtr->inputs()[2]->setValue(int64_t(2));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], doNPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(scene.graph().connect(resetPtr->outputs()[0], doNPtr->inputs()[1]),
            nullptr);
  ASSERT_NE(
      scene.graph().connect(doNPtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(doNPtr->pulseCount(), 2u);
  EXPECT_EQ(doNPtr->blockedCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 2);

  scene.graph().processNode(resetPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(doNPtr->resetCount(), 1u);
  EXPECT_EQ(doNPtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 3);
  scene.stop();
}

TEST(PhGraphDataflowTest, FlipFlopNodeAlternatesOutputs) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto reset = std::make_shared<PhManualTriggerNode>();
  auto flipFlop = std::make_shared<PhFlipFlopNode>();
  auto aCounter = std::make_shared<ExecCountingGraphNode>();
  auto bCounter = std::make_shared<ExecCountingGraphNode>();
  aCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  bCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *resetPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(reset));
  auto *flipFlopPtr =
      static_cast<PhFlipFlopNode *>(scene.graph().addNode(flipFlop));
  auto *aPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(aCounter));
  auto *bPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(bCounter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], flipFlopPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(resetPtr->outputs()[0], flipFlopPtr->inputs()[1]),
      nullptr);
  ASSERT_NE(scene.graph().connect(flipFlopPtr->outputs()[0], aPtr->inputs()[0]),
            nullptr);
  ASSERT_NE(scene.graph().connect(flipFlopPtr->outputs()[1], bPtr->inputs()[0]),
            nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(flipFlopPtr->aCount(), 2u);
  EXPECT_EQ(flipFlopPtr->bCount(), 1u);
  EXPECT_EQ(aPtr->processCount, 2);
  EXPECT_EQ(bPtr->processCount, 1);

  scene.graph().processNode(resetPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(flipFlopPtr->resetCount(), 1u);
  EXPECT_EQ(flipFlopPtr->aCount(), 3u);
  EXPECT_EQ(aPtr->processCount, 3);
  scene.stop();
}

TEST(PhGraphDataflowTest, SwitchNodePulsesSelectedOutput) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto switchNode = std::make_shared<PhSwitchNode>();
  auto selected = std::make_shared<ExecCountingGraphNode>();
  auto clamped = std::make_shared<ExecCountingGraphNode>();
  selected->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  clamped->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *switchPtr =
      static_cast<PhSwitchNode *>(scene.graph().addNode(switchNode));
  auto *selectedPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(selected));
  auto *clampedPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(clamped));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], switchPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(switchPtr->outputs()[2], selectedPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(switchPtr->outputs()[3], clampedPtr->inputs()[0]),
      nullptr);

  scene.start();
  switchPtr->inputs()[1]->setValue(int64_t(2));
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(switchPtr->lastIndex(), 2);
  EXPECT_EQ(selectedPtr->processCount, 1);
  EXPECT_EQ(clampedPtr->processCount, 0);

  switchPtr->inputs()[1]->setValue(int64_t(42));
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(switchPtr->lastIndex(), 3);
  EXPECT_EQ(selectedPtr->processCount, 1);
  EXPECT_EQ(clampedPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, RandomNodeOutputsValueAndExecPulse) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto random = std::make_shared<PhRandomNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *randomPtr = static_cast<PhRandomNode *>(scene.graph().addNode(random));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  randomPtr->inputs()[1]->setValue(5.0);
  randomPtr->inputs()[2]->setValue(6.0);
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], randomPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(randomPtr->outputs()[1], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  const double value = randomPtr->outputs()[0]->value().toReal();
  EXPECT_GE(value, 5.0);
  EXPECT_LE(value, 6.0);
  EXPECT_EQ(randomPtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, ThrottleNodeBlocksUntilIntervalElapsed) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto throttle = std::make_shared<PhThrottleNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  throttle->setIntervalSeconds(0.5);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *throttlePtr =
      static_cast<PhThrottleNode *>(scene.graph().addNode(throttle));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], throttlePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(throttlePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(throttlePtr->pulseCount(), 1u);
  EXPECT_EQ(throttlePtr->blockedCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);

  scene.update(0.5);
  scene.graph().processNode(triggerPtr);
  EXPECT_EQ(throttlePtr->pulseCount(), 2u);
  EXPECT_EQ(counterPtr->processCount, 2);
  scene.stop();
}

TEST(PhGraphDataflowTest, DebounceNodeEmitsAfterQuietInterval) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto debounce = std::make_shared<PhDebounceNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  debounce->setDelaySeconds(0.5);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *debouncePtr =
      static_cast<PhDebounceNode *>(scene.graph().addNode(debounce));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], debouncePtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(debouncePtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  scene.update(0.25);
  EXPECT_TRUE(debouncePtr->waiting());
  EXPECT_EQ(debouncePtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.graph().processNode(triggerPtr);
  scene.update(0.49);
  EXPECT_EQ(debouncePtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.update(0.01);
  EXPECT_FALSE(debouncePtr->waiting());
  EXPECT_EQ(debouncePtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, TweenNodeAnimatesValueAndFinishes) {
  PhGraphScene scene;
  auto trigger = std::make_shared<PhManualTriggerNode>();
  auto tween = std::make_shared<PhTweenNode>();
  auto updatedCounter = std::make_shared<ExecCountingGraphNode>();
  auto finishedCounter = std::make_shared<ExecCountingGraphNode>();
  tween->setDurationSeconds(1.0);
  tween->setEasing(PhTweenEasing::EaseInQuad);
  updatedCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  finishedCounter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *triggerPtr =
      static_cast<PhManualTriggerNode *>(scene.graph().addNode(trigger));
  auto *tweenPtr = static_cast<PhTweenNode *>(scene.graph().addNode(tween));
  auto *updatedPtr = static_cast<ExecCountingGraphNode *>(
      scene.graph().addNode(updatedCounter));
  auto *finishedPtr = static_cast<ExecCountingGraphNode *>(
      scene.graph().addNode(finishedCounter));
  tweenPtr->inputs()[1]->setValue(10.0);
  tweenPtr->inputs()[2]->setValue(18.0);
  ASSERT_NE(
      scene.graph().connect(triggerPtr->outputs()[0], tweenPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(tweenPtr->outputs()[2], updatedPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(tweenPtr->outputs()[3], finishedPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.graph().processNode(triggerPtr);
  EXPECT_TRUE(tweenPtr->running());
  EXPECT_DOUBLE_EQ(tweenPtr->progress(), 0.0);
  EXPECT_DOUBLE_EQ(tweenPtr->lastValue(), 10.0);
  EXPECT_EQ(updatedPtr->processCount, 1);
  EXPECT_EQ(finishedPtr->processCount, 0);

  scene.update(0.5);
  EXPECT_TRUE(tweenPtr->running());
  EXPECT_DOUBLE_EQ(tweenPtr->progress(), 0.5);
  EXPECT_DOUBLE_EQ(tweenPtr->lastValue(), 12.0);
  EXPECT_EQ(updatedPtr->processCount, 2);
  EXPECT_EQ(finishedPtr->processCount, 0);

  scene.update(0.5);
  EXPECT_FALSE(tweenPtr->running());
  EXPECT_DOUBLE_EQ(tweenPtr->progress(), 1.0);
  EXPECT_DOUBLE_EQ(tweenPtr->lastValue(), 18.0);
  EXPECT_EQ(updatedPtr->processCount, 3);
  EXPECT_EQ(finishedPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, NextTickNodeDelaysExecByOneUpdate) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto nextTick = std::make_shared<PhNextTickNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  timer->setIntervalSeconds(0.0);
  timer->setRepeat(false);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *timerPtr = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *nextPtr =
      static_cast<PhNextTickNode *>(scene.graph().addNode(nextTick));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(scene.graph().connect(timerPtr->outputs()[0], nextPtr->inputs()[0]),
            nullptr);
  ASSERT_NE(
      scene.graph().connect(nextPtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(nextPtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.update(0.016);
  EXPECT_EQ(nextPtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

TEST(PhGraphDataflowTest, DelayNodeEmitsAfterElapsedTime) {
  PhGraphScene scene;
  auto timer = std::make_shared<PhTimerNode>();
  auto delay = std::make_shared<PhDelayNode>();
  auto counter = std::make_shared<ExecCountingGraphNode>();
  timer->setIntervalSeconds(0.0);
  timer->setRepeat(false);
  delay->setDelaySeconds(0.5);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);

  auto *timerPtr = static_cast<PhTimerNode *>(scene.graph().addNode(timer));
  auto *delayPtr = static_cast<PhDelayNode *>(scene.graph().addNode(delay));
  auto *counterPtr =
      static_cast<ExecCountingGraphNode *>(scene.graph().addNode(counter));
  ASSERT_NE(
      scene.graph().connect(timerPtr->outputs()[0], delayPtr->inputs()[0]),
      nullptr);
  ASSERT_NE(
      scene.graph().connect(delayPtr->outputs()[0], counterPtr->inputs()[0]),
      nullptr);

  scene.start();
  scene.update(0.1);
  EXPECT_EQ(delayPtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.update(0.49);
  EXPECT_EQ(delayPtr->pulseCount(), 0u);
  EXPECT_EQ(counterPtr->processCount, 0);

  scene.update(0.01);
  EXPECT_EQ(delayPtr->pulseCount(), 1u);
  EXPECT_EQ(counterPtr->processCount, 1);
  scene.stop();
}

// Played again, the nodes count their pulses from 0 again: those counts must
// still fire, and the last play's must not fire again.
TEST(PhGraphDataflowTest, PlayedAgainADelayWaitsAgain) {
  PhGraphScene scene;
  auto *timer = static_cast<PhTimerNode *>(
      scene.graph().addNode(std::make_shared<PhTimerNode>()));
  auto *delay = static_cast<PhDelayNode *>(
      scene.graph().addNode(std::make_shared<PhDelayNode>()));
  auto *counter = static_cast<ExecCountingGraphNode *>(
      scene.graph().addNode(std::make_shared<ExecCountingGraphNode>()));
  timer->setIntervalSeconds(0.0);
  timer->setRepeat(false);
  delay->setDelaySeconds(0.5);
  counter->setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  ASSERT_NE(scene.graph().connect(timer->outputs()[0], delay->inputs()[0]),
            nullptr);
  ASSERT_NE(scene.graph().connect(delay->outputs()[0], counter->inputs()[0]),
            nullptr);

  for (int play = 1; play <= 2; ++play) {
    scene.start();
    scene.update(0.1);
    scene.update(0.3);
    EXPECT_EQ(counter->processCount, play - 1) << "play " << play;
    scene.update(0.2);
    EXPECT_EQ(counter->processCount, play) << "play " << play;
    scene.stop();
  }
}

TEST(PhGraphDataflowTest, PauseStepResume) {
  PhGraphScene scene;
  auto a = std::make_shared<PhValueNode>();
  auto math = std::make_shared<PhMathNode>();
  a->setValue(1.0);
  auto *ap = scene.graph().addNode(a);
  auto *mp = scene.graph().addNode(math);
  scene.graph().connect(ap->outputs()[0], mp->inputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 1.0);

  scene.pause();
  EXPECT_FALSE(scene.isRunning());
  // While paused, the loop update is a no-op...
  a->setValue(2.0);
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 1.0);
  // ...but an explicit Step advances one frame.
  scene.step();
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 2.0);

  // Resume returns to Running and the loop drives evaluation again.
  scene.resume();
  EXPECT_TRUE(scene.isRunning());
  a->setValue(5.0);
  scene.update(0.016);
  EXPECT_DOUBLE_EQ(mp->outputs()[0]->value().toReal(), 5.0);
  scene.stop();
}

TEST(PhGraphDataflowTest, TypedNodeRoundTrip) {
  PhGraphScene scene;
  auto v = std::make_shared<PhValueNode>();
  v->setValue(42.0);
  auto m = std::make_shared<PhMathNode>();
  m->setOperation(PhMathNode::Operation::Multiply);
  m->setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  auto *vp = scene.graph().addNode(v);
  auto *mp = scene.graph().addNode(m);
  scene.graph().connect(vp->outputs()[0], mp->inputs()[0]);

  PhArchive archive = scene.saveArchive();
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));

  auto *lv = dynamic_cast<PhValueNode *>(loaded.graph().findNode(v->id()));
  auto *lm = dynamic_cast<PhMathNode *>(loaded.graph().findNode(m->id()));
  ASSERT_NE(lv, nullptr);
  ASSERT_NE(lm, nullptr);
  EXPECT_DOUBLE_EQ(lv->value(), 42.0);
  EXPECT_EQ(lv->executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);
  EXPECT_EQ(lm->operation(), PhMathNode::Operation::Multiply);
  // How a node runs is its kind's, not saved with it: a saved one would
  // outlive a change to the kind.
  EXPECT_EQ(lm->executionPolicy(), PhMathNode().executionPolicy());
  EXPECT_EQ(loaded.graph().connections().size(), 1u);
  EXPECT_TRUE(loaded.graph().connections().front()->isValid());
}

TEST(PhGraphDataflowTest, AsyncTriggerPolicyRoundTrip) {
  PhGraphScene scene;
  auto process = std::make_shared<PhProcessNode>();
  process->setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  scene.graph().addNode(process);

  PhArchive archive = scene.saveArchive();
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));

  auto *loadedProcess =
      dynamic_cast<PhProcessNode *>(loaded.graph().findNode(process->id()));
  ASSERT_NE(loadedProcess, nullptr);
  EXPECT_EQ(loadedProcess->triggerPolicy(),
            PhAsyncTriggerPolicy::IgnoreWhileRunning);
}

TEST(PhGraphTriggerStateTest, DetectsExecPulseEdges) {
  PhGraphTriggerState trigger;

  EXPECT_FALSE(trigger.detect(PhVariant()));
  EXPECT_FALSE(trigger.observed());

  EXPECT_FALSE(trigger.detect(PhVariant(std::string())));
  EXPECT_TRUE(trigger.observed());

  EXPECT_FALSE(trigger.detect(PhVariant(std::string())));
  EXPECT_FALSE(trigger.changed(PhVariant(std::string())));
  EXPECT_TRUE(trigger.changed(PhVariant(std::string("1"))));

  EXPECT_TRUE(trigger.detect(PhVariant(std::string("1"))));
  EXPECT_FALSE(trigger.detect(PhVariant(std::string("1"))));
  EXPECT_TRUE(trigger.detect(PhVariant(std::string("2"))));

  trigger.reset();
  EXPECT_FALSE(trigger.observed());
  EXPECT_TRUE(trigger.detect(PhVariant(std::string("go"))));
}

// A pin drives its property while something is wired into it: a text by
// itself, a number, an enum by its name. Unwired, what was set by hand stays.
TEST(PhGraphSceneTest, APinDrivesItsProperty) {
  PhGraphScene scene;
  auto agentOwned = std::make_shared<PhAgentNode>();
  auto *agent = agentOwned.get();
  scene.graph().addNode(agentOwned);
  auto text = std::make_shared<PhTextNode>();
  text->setText("あなたは猫のミミです。");
  scene.graph().addNode(text);
  auto mode = std::make_shared<PhTextNode>();
  mode->setText("OnChange");
  scene.graph().addNode(mode);
  auto value = std::make_shared<PhValueNode>();
  value->setValue(2.5);
  scene.graph().addNode(value);

  ASSERT_TRUE(agent->exposeProperty("instructions"));
  ASSERT_TRUE(agent->exposeProperty("mode"));
  PhGraphPort *interval = agent->exposeProperty("interval");
  ASSERT_TRUE(interval);
  EXPECT_EQ(interval->dataType(), "number");
  EXPECT_EQ(interval->drivesProperty(), "interval");
  EXPECT_FALSE(agent->exposeProperty("instructions")); // already has its pin
  EXPECT_FALSE(agent->canExposeProperty("no such property"));
  ASSERT_TRUE(scene.graph().connectByPortNames(text.get(), "out", agent,
                                               "instructions"));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(mode.get(), "out", agent, "mode"));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(value.get(), "out", agent, "interval"));
  scene.start();
  scene.graph().process();
  EXPECT_EQ(agent->instructions(), "あなたは猫のミミです。");
  EXPECT_EQ(agent->mode(), PhAgentRunMode::OnChange);
  EXPECT_DOUBLE_EQ(agent->interval(), 2.5);

  for (auto *connection : scene.graph().connectionsForNode(text.get()))
    scene.graph().removeConnection(connection);
  agent->setInstructions("by hand");
  text->setText("not wired");
  scene.graph().process();
  EXPECT_EQ(agent->instructions(), "by hand");
  scene.stop();

  // The pin is a port like any other: it is saved, and drives on loading.
  auto loaded = std::dynamic_pointer_cast<PhAgentNode>(
      PhGraphArchive::createNode(PhGraphArchive::saveNode(*agent)));
  ASSERT_TRUE(loaded);
  ASSERT_TRUE(loaded->propertyPin("interval"));
  EXPECT_EQ(loaded->propertyPin("interval")->id(), interval->id());
}

// Taking a pin away keeps it and its wire; undo puts back the same pin,
// connected as it was.
TEST(PhGraphSceneTest, APropertyPinCommandUndoesWithItsWire) {
  PhGraphScene scene;
  auto agentOwned = std::make_shared<PhAgentNode>();
  auto *agent = agentOwned.get();
  scene.graph().addNode(agentOwned);
  auto text = std::make_shared<PhTextNode>();
  scene.graph().addNode(text);

  PhPropertyPinCommand expose(agent, "instructions", true);
  expose.execute();
  PhGraphPort *pin = agent->propertyPin("instructions");
  ASSERT_TRUE(pin);
  const std::string pinId = pin->id();
  ASSERT_TRUE(scene.graph().connectByPortNames(text.get(), "out", agent,
                                               "instructions"));

  PhPropertyPinCommand remove(agent, "instructions", false);
  remove.execute();
  EXPECT_FALSE(agent->propertyPin("instructions"));
  EXPECT_TRUE(scene.graph().connectionsForNode(text.get()).empty());

  remove.undo();
  ASSERT_TRUE(agent->propertyPin("instructions"));
  EXPECT_EQ(agent->propertyPin("instructions")->id(), pinId);
  EXPECT_EQ(scene.graph().connectionsForNode(text.get()).size(), 1u);

  remove.execute();
  expose.undo(); // already gone: nothing to take
  EXPECT_FALSE(agent->propertyPin("instructions"));
}

// A number drives an actuator: the device nodes speak the graph's own word
// for it, so a script's or a Value's output wires straight in.
TEST(PhGraphSceneTest, ANumberDrivesAnActuator) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto actuator = std::make_shared<PhActuatorNode>();
  scene.graph().addNode(value);
  scene.graph().addNode(actuator);
  EXPECT_TRUE(scene.graph().connectByPortNames(value.get(), "out",
                                               actuator.get(), "value"));
}

// A wire the ports refuse is not made, and is not a step to undo: the one who
// asked hears why instead of a success that changed nothing.
TEST(PhGraphSceneTest, AConnectionThePortsRefuseSaysWhy) {
  PhGraphScene scene;
  auto text = std::make_shared<PhTextNode>();
  auto actuator = std::make_shared<PhActuatorNode>();
  scene.graph().addNode(text);
  scene.graph().addNode(actuator);
  PhConnectGraphCommand connect(&scene.graph(), text->findOutput("out"),
                                actuator->findInput("value"));
  const std::string why = connect.whyNot();
  EXPECT_NE(why.find("number"), std::string::npos) << why;
  EXPECT_NE(why.find("string"), std::string::npos) << why;

  PhCommandServer commands;
  commands.execute(std::make_unique<PhConnectGraphCommand>(
      &scene.graph(), text->findOutput("out"), actuator->findInput("value")));
  EXPECT_TRUE(scene.graph().connectionsForNode(actuator.get()).empty());
  EXPECT_FALSE(commands.canUndo());
}

// A graph saved by an older engine opens with the ports the nodes declare
// now: a port whose type changed takes the new type (or no wire could reach
// it), and one added since appears. The saved ids still hold the wires.
TEST(PhGraphArchiveTest, AnOldGraphOpensWithTheNodesPortsAsDeclaredNow) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto actuator = std::make_shared<PhActuatorNode>();
  auto camera = std::make_shared<PhCameraSensorNode>();
  scene.graph().addNode(value);
  scene.graph().addNode(actuator);
  scene.graph().addNode(camera);
  ASSERT_TRUE(scene.graph().connectByPortNames(value.get(), "out",
                                               actuator.get(), "value"));
  PhArchive archive = scene.saveArchive();

  // As an older engine wrote it: the actuator's value a "float", the camera
  // without its frame output.
  for (PhArchive &node : archive["nodes"].elements()) {
    std::vector<PhArchive> &ports = node["ports"].elements();
    for (PhArchive &port : ports)
      if (port.find("dataType") && port["dataType"].asString() == "number" &&
          node.find("name") && node["name"].asString() == "Actuator")
        port["dataType"] = PhArchive(std::string("float"));
    std::erase_if(ports, [](const PhArchive &port) {
      const PhArchive *dataType = port.find("dataType");
      return dataType && dataType->asString() == "cameraFrame";
    });
  }

  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchive(archive));
  auto *a = loaded.graph().findNode(actuator->id());
  auto *c = loaded.graph().findNode(camera->id());
  ASSERT_TRUE(a && c);
  EXPECT_EQ(a->findInput("value")->dataType(), "number");
  EXPECT_EQ(loaded.graph().connectionsForNode(a).size(), 1u) << "the wire held";
  ASSERT_TRUE(c->findOutput("frame"));
  EXPECT_EQ(c->findOutput("frame")->dataType(), "cameraFrame");
}

// Two nodes with nothing between them run in the order of the graph, in every
// graph and at every start: what they do outside it (a log, a device) is done
// in the same order each time.
TEST(PhGraphSceneTest, NodesWithNothingBetweenThemRunInTheOrderOfTheGraph) {
  class NotingNode : public PhGraphNode {
  public:
    NotingNode(std::vector<int> &order, int index)
        : _order(order), _index(index) {
      setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
    }
    void process() override { _order.push_back(_index); }

  private:
    std::vector<int> &_order;
    int _index;
  };

  std::vector<int> order;
  std::vector<int> expected;
  PhGraphScene scene;
  for (int i = 0; i < 50; ++i) {
    scene.graph().addNode(std::make_shared<NotingNode>(order, i));
    expected.push_back(i);
  }
  PhGraphExecutor executor(scene.graph().rootContainer());
  executor.update({});
  EXPECT_EQ(order, expected);
}

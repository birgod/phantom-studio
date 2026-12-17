#include "graph/nodes/debug/PhLogNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/nodes/math/PhValueNode.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>

#include <gtest/gtest.h>

namespace {

void feed(PhLogNode &node, const PhVariant &value) {
  node.getInputs().front()->setValue(value);
  node.process();
}

} // namespace

TEST(PhLogNode, LogsOnlyOnChange) {
  PhLogNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);
  node.startNode();

  // Empty payload (as a sticky source emits before data) is not logged.
  feed(node, PhVariant(std::string()));
  EXPECT_EQ(node.logCount(), 0u);

  // First real value logs.
  feed(node, PhVariant(std::string("packet-1")));
  EXPECT_EQ(node.logCount(), 1u);

  // Same value on following frames does not re-log.
  feed(node, PhVariant(std::string("packet-1")));
  feed(node, PhVariant(std::string("packet-1")));
  EXPECT_EQ(node.logCount(), 1u);

  // A new value logs again.
  feed(node, PhVariant(std::string("packet-2")));
  EXPECT_EQ(node.logCount(), 2u);
  EXPECT_EQ(node.lastValueString(), "packet-2");
}

TEST(PhLogNode, GraphUpdateLogsOnlyWhenInputChanges) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  value->setValue(1.0);

  auto *vp = scene.graph().addNode(value);
  auto *lp = static_cast<PhLogNode *>(scene.graph().addNode(log));
  scene.graph().connect(vp->getOutputs()[0], lp->getInputs()[0]);

  scene.start();
  scene.update(0.016);
  EXPECT_EQ(lp->logCount(), 1u);
  EXPECT_DOUBLE_EQ(lp->lastValue().toReal(), 1.0);

  scene.update(0.016);
  EXPECT_EQ(lp->logCount(), 1u);

  value->setValue(2.0);
  scene.update(0.016);
  EXPECT_EQ(lp->logCount(), 2u);
  EXPECT_DOUBLE_EQ(lp->lastValue().toReal(), 2.0);
  scene.stop();
}

TEST(PhLogNode, EveryFrameWhenChangeDisabled) {
  PhLogNode node;
  node.setLogOnChange(false);
  node.startNode();

  feed(node, PhVariant(std::string("x")));
  feed(node, PhVariant(std::string("x")));
  feed(node, PhVariant(std::string("x")));
  EXPECT_EQ(node.logCount(), 3u);

  // Empty payloads are still skipped.
  feed(node, PhVariant(std::string()));
  EXPECT_EQ(node.logCount(), 3u);
}

TEST(PhLogNode, GraphUpdateLogsEveryFrameWhenChangeDisabled) {
  PhGraphScene scene;
  auto value = std::make_shared<PhValueNode>();
  auto log = std::make_shared<PhLogNode>();
  value->setValue(1.0);
  log->setLogOnChange(false);

  auto *vp = scene.graph().addNode(value);
  auto *lp = static_cast<PhLogNode *>(scene.graph().addNode(log));
  scene.graph().connect(vp->getOutputs()[0], lp->getInputs()[0]);

  scene.start();
  scene.update(0.016);
  scene.update(0.016);
  scene.update(0.016);
  scene.stop();

  EXPECT_EQ(lp->logCount(), 3u);
}

TEST(PhLogNode, StartResetsState) {
  PhLogNode node;
  node.startNode();
  feed(node, PhVariant(std::string("a")));
  EXPECT_EQ(node.logCount(), 1u);

  node.stopNode();
  node.startNode(); // fresh run logs the first value again
  feed(node, PhVariant(std::string("a")));
  EXPECT_EQ(node.logCount(), 1u);
}

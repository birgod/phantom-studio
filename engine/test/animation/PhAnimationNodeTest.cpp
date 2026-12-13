#include <animation/PhAnimationClip.hpp>
#include <animation/PhKeyframe.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/animation/PhAnimationNode.hpp>

#include <memory>

#include <gtest/gtest.h>

namespace {
// Scalar track "v" moving 0 -> target over 1 second.
PhAnimationClip scalarClip(double target) {
  PhAnimationClip clip;
  clip.setKeyframe("v", "double", 0, PhKeyframe(0.0, 0.0, PhKeyInterp::Linear));
  clip.setKeyframe("v", "double", 0,
                   PhKeyframe(1.0, target, PhKeyInterp::Linear));
  return clip;
}
} // namespace

TEST(PhAnimationNodeTest, TypeIsRegistered) {
  EXPECT_NE(PhTypeRegistry::getType<PhAnimationNode>(), nullptr);
}

TEST(PhAnimationNodeTest, AutoPlayAdvancesAndOutputs) {
  PhAnimationNode node;
  node.setClip(scalarClip(10.0));
  node.setAutoPlay(true);
  node.sceneStart();
  EXPECT_TRUE(node.running());

  node.sceneUpdate(0.5);
  node.process();
  EXPECT_NEAR(node.findOutput("value")->value().toReal(), 5.0, 1e-4);
  EXPECT_NEAR(node.findOutput("progress")->value().toReal(), 0.5, 1e-4);

  node.sceneUpdate(0.5);
  node.process();
  EXPECT_NEAR(node.findOutput("value")->value().toReal(), 10.0, 1e-4);
  EXPECT_FALSE(node.running()); // non-looping clip finishes
  EXPECT_GT(node.findOutput("done")->value().toReal(), 0.0);
}

TEST(PhAnimationNodeTest, ExternalTimeInputOverrides) {
  PhAnimationNode node;
  node.setClip(scalarClip(10.0));
  node.setAutoPlay(false);
  node.sceneStart();

  node.findInput("time")->setValue(PhVariant(0.25));
  node.process();
  EXPECT_NEAR(node.findOutput("value")->value().toReal(), 2.5, 1e-4);
}

TEST(PhAnimationNodeTest, VectorTrackOutputsComposedVariant) {
  PhAnimationClip clip;
  auto &tr = clip.track("pos", "Vector3f");
  tr.ensureChannels(3);
  tr.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  tr.channel(0).insertKey({1.0, 8.0, PhKeyInterp::Linear});
  tr.channel(1).insertKey({0.0, 0.0});
  tr.channel(2).insertKey({0.0, 0.0});

  PhAnimationNode node;
  node.setClip(clip);
  node.setAutoPlay(false);
  node.sceneStart();
  node.findInput("time")->setValue(PhVariant(0.5));
  node.process();

  auto vec = node.findOutput("value")->value().getAs<PhVector3f>();
  ASSERT_TRUE(vec);
  EXPECT_NEAR(vec->x(), 4.0f, 1e-4);
}

TEST(PhAnimationNodeTest, LoopWrapsExternalTime) {
  PhAnimationNode node;
  node.setClip(scalarClip(10.0));
  node.setLoop(true);
  node.setAutoPlay(false);
  node.sceneStart();

  // t=2.5 wraps into [0,1) -> 0.5 -> value 5.
  node.findInput("time")->setValue(PhVariant(2.5));
  node.process();
  EXPECT_NEAR(node.findOutput("value")->value().toReal(), 5.0, 1e-4);
}

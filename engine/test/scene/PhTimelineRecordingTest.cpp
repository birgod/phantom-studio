// What a timeline records in a scene: that it stays when the scene stops, that
// it can be undone, and that a variable is recorded as a property is.

#include <animation/PhKeyframe.hpp>
#include <animation/PhTimeline.hpp>
#include <command/PhCommandServer.hpp>
#include <math/PhVector.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include "PhGraphAssetsTest.hpp"

#include <memory>
#include <string>

namespace {

class PhTimelineRecordingTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    scene = std::make_shared<PhScene3d>();
    node = scene->createNode("Moved");
    auto *component = static_cast<PhTimelineComponent3d *>(
        scene->createNode("Timeline")->createComponent("TimelineComponent3d"));
    component->setAutoPlay(false);
    componentId = component->id();
    ASSERT_TRUE(scenes().registerScene(kName, scene));
    runtime = scenes().findRuntimeForSceneId(scene->id());
    ASSERT_NE(runtime, nullptr);
  }
  void TearDown() override {
    runtime.reset();
    scenes().unregisterScene(kName);
    PhGraphAssetsTest::TearDown();
  }

  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }
  static PhCommandServer &commands() {
    return PhEngine::instance().getSubsystem<PhCommandServer>();
  }
  PhTimelineComponent3d &timeline() const {
    return *static_cast<PhTimelineComponent3d *>(
        scene->findObjectById(componentId));
  }

  // An Animation track to record on, with a key for each path at 0.
  void setTrack(const std::string &target, const std::string &path,
                const std::string &typeName, const PhVariant &value) {
    PhTimeline tl;
    tl.setDuration(10.0);
    auto &track = tl.addTrack(PhTimelineTrackKind::Animation);
    track.target = target;
    track.record = true;
    track.clips.emplace_back().animation.recordValue(path, typeName, 0.0,
                                                     value);
    timeline().setTimeline(tl);
  }
  void start() {
    runtime->start();
    timeline().player().setClock([this] { return clock; });
    timeline().setRecording(true);
    timeline().play();
    step();
  }
  void step(int times = 1) {
    while (times-- > 0) {
      clock += 1.0 / 60.0;
      runtime->flush();
      scene->update(1.0 / 60.0);
    }
  }
  size_t keys() const {
    return timeline()
        .timeline()
        .tracks()[0]
        .clips[0]
        .animation.tracks()[0]
        .channels()[0]
        .keyCount();
  }

  static constexpr const char *kName = "timeline-recording-test";
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhNode3d *node = nullptr;
  std::string componentId;
  double clock = 0.0;
};

} // namespace

TEST_F(PhTimelineRecordingTest, WhatWasRecordedStaysWhenTheSceneStops) {
  const std::string nodeId = node->id();
  setTrack(nodeId, "position", "Vector3f",
           PhVariant(std::make_shared<PhVector3f>(0, 0, 0)));
  start();
  step(5);
  for (int i = 0; i < 30; ++i) {
    node->transform().setPosition(PhVector3f(static_cast<float>(i), 0, 0));
    step();
  }
  runtime->stop(); // in the middle of it
  runtime->flush();
  EXPECT_FALSE(timeline().recording());
  EXPECT_GT(keys(), 2u);
  auto *back = static_cast<PhNode3d *>(scene->findObjectById(nodeId));
  EXPECT_NEAR(back->transform().position().x(), 0.0, 1e-6)
      << "the rest is as it was";

  commands().undo();
  runtime->flush();
  EXPECT_EQ(keys(), 1u);
  commands().redo();
  runtime->flush();
  EXPECT_GT(keys(), 2u);
}

TEST_F(PhTimelineRecordingTest, OneMadeAndUndoneWhileItPlaysStaysAsItIsLeft) {
  setTrack(node->id(), "position", "Vector3f",
           PhVariant(std::make_shared<PhVector3f>(0, 0, 0)));
  start();
  node->transform().setPosition(PhVector3f(5, 0, 0));
  step(20);
  timeline().pause();
  step(2);
  EXPECT_GT(keys(), 1u) << "there as soon as it no longer plays";
  runtime->stop();
  runtime->flush();
  EXPECT_GT(keys(), 1u);

  const size_t before = keys();
  start();
  step(10);
  node->transform().setPosition(PhVector3f(-3, 0, 0));
  step(20);
  timeline().setRecording(false);
  step();
  EXPECT_NE(keys(), before);
  commands().undo();
  runtime->flush();
  EXPECT_EQ(keys(), before);
  runtime->stop();
  runtime->flush();
  EXPECT_EQ(keys(), before);
}

TEST_F(PhTimelineRecordingTest, AVariableIsRecordedAndPlayed) {
  auto show = std::make_shared<PhVariablesResource>();
  show->setName("Show");
  show->setVariables({"level (number 0..1) = 0.5", "other (number) = 1"});
  setTrack(show->id(), "current[level]", "double", PhVariant(0.25));
  start();
  step(2);
  EXPECT_NEAR(show->value("level").toReal(), 0.25, 1e-9);
  show->setValue("other", PhVariant(7.0));
  show->setValue("level", PhVariant(0.75));
  step(30);
  EXPECT_NEAR(show->value("level").toReal(), 0.75, 1e-9);
  EXPECT_NEAR(show->value("other").toReal(), 7.0, 1e-9)
      << "the others are nothing of its";
  timeline().setRecording(false);
  step();
  EXPECT_GT(keys(), 1u);
  runtime->stop();
  runtime->flush();
  EXPECT_NEAR(show->value("level").toReal(), 0.5, 1e-9);

  runtime->start();
  timeline().player().setClock([this] { return clock; });
  timeline().play();
  step(20);
  EXPECT_NEAR(show->value("level").toReal(), 0.75, 1e-3);
}
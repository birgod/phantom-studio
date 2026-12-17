#include <PhEngine.hpp>
#include <core/PhObjectAffinity.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <memory>
#include <thread>

#include <gtest/gtest.h>

// Whose thread an object is touched on, kept where a reference reads it
// without touching the object (PhObjectCell::affinity). It has to follow every
// way an object joins and leaves a scene; a path that forgets would send a
// call to the wrong thread.
namespace {

const void *sceneOf(const PhScene &scene) { return &scene; }

TEST(PhObjectAffinityTest, ASceneIsItsOwn) {
  PhScene3d scene;
  EXPECT_EQ(scene.getAffinity(), sceneOf(scene));
}

TEST(PhObjectAffinityTest, NodesAndComponentsFollowTheirScene) {
  PhScene3d first;
  PhScene3d second;
  PhNode3d *node = first.getRootNode()->createChild("Node");
  PhNode3d *child = node->createChild("Child");
  auto *component = child->createComponent("Component3d");
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(node->getAffinity(), sceneOf(first));
  EXPECT_EQ(child->getAffinity(), sceneOf(first));
  EXPECT_EQ(component->getAffinity(), sceneOf(first));

  node->moveTo(*second.getRootNode());
  EXPECT_EQ(child->getAffinity(), sceneOf(second));
  EXPECT_EQ(component->getAffinity(), sceneOf(second));

  // Taken out, it stays with the thread that took it: that is where it is
  // touched -- and destroyed -- next.
  auto taken = second.getRootNode()->takeChild(node);
  EXPECT_EQ(child->getAffinity(), sceneOf(second));
  EXPECT_EQ(component->getAffinity(), sceneOf(second));

  auto detached = child->detachComponent(component);
  first.getRootNode()->addChild(std::move(taken));
  EXPECT_EQ(child->getAffinity(), sceneOf(first));
  EXPECT_EQ(detached->getAffinity(), sceneOf(second));
  child->addComponent(detached);
  EXPECT_EQ(detached->getAffinity(), sceneOf(first));
}

TEST(PhObjectAffinityTest, Nodes2dAndComponentsFollowTheirScene) {
  PhSceneComposite scene;
  auto loose = std::make_unique<PhLayer>("Layer");
  auto component = std::make_shared<PhLayerComponent>();
  loose->addComponent(component);
  EXPECT_EQ(component->getAffinity(), nullptr);
  PhLayer *layer = scene.getRootLayer()->addChild(std::move(loose));
  EXPECT_EQ(layer->getAffinity(), sceneOf(scene));
  EXPECT_EQ(component->getAffinity(), sceneOf(scene));
}

TEST(PhObjectAffinityTest, GraphNodesAndTheirPortsFollowTheirGraph) {
  PhGraphScene graph;
  auto *node = graph.graph().addNode(std::make_shared<PhGraphNode>("A"));
  PhGraphPort *before = node->addInput("before", "float");
  EXPECT_EQ(node->getAffinity(), sceneOf(graph));
  EXPECT_EQ(before->getAffinity(), sceneOf(graph));
  PhGraphPort *after = node->addOutput("after", "float");
  EXPECT_EQ(after->getAffinity(), sceneOf(graph));

  auto detached = graph.graph().detachNode(node);
  EXPECT_EQ(detached->getAffinity(), sceneOf(graph));
  EXPECT_EQ(before->getAffinity(), sceneOf(graph));
}

// A call sent by reference reaches the object's thread without the sending
// thread touching the object -- and still gets there to find it gone.
TEST(PhObjectAffinityTest, ACallByReferenceRunsWhereTheObjectLives) {
  auto server = std::make_unique<PhSceneServer>();
  auto *scenes = server.get();
  scenes->initialize();
  PhEngine::getInstance().registerSubsystem(std::move(server));

  auto scene = std::make_shared<PhScene3d>();
  ASSERT_TRUE(scenes->registerScene("affinity.scene", scene));
  auto runtime = scenes->getRuntimeForSceneId(scene->getId());
  ASSERT_TRUE(runtime);
  runtime->setThreaded(true);

  PhNode3d *node = nullptr;
  runtime->runTaskSync(
      [&](PhScene &) { node = scene->getRootNode()->createChild("Node"); });
  const PhRef<PhObject> watched(static_cast<PhObject *>(node));

  std::thread::id ranOn;
  bool found = false;
  phRunWhereOwned(watched, [&] {
    ranOn = std::this_thread::get_id();
    found = watched.get() != nullptr;
  });
  EXPECT_NE(ranOn, std::this_thread::get_id());
  EXPECT_TRUE(found);

  runtime->runTaskSync(
      [&](PhScene &) { scene->getRootNode()->takeChild(node); });
  found = true;
  phRunWhereOwned(watched, [&] {
    ranOn = std::this_thread::get_id();
    found = watched.get() != nullptr;
  });
  EXPECT_NE(ranOn, std::this_thread::get_id());
  EXPECT_FALSE(found);

  runtime->setThreaded(false);
  scenes->unregisterScene("affinity.scene");
}

} // namespace

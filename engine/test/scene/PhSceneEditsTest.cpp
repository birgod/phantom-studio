#include <command/PhCommandServer.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/debug/PhLogNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Ids = std::vector<std::string>;

std::vector<std::string> childNames(const PhNode3d &parent) {
  std::vector<std::string> names;
  for (size_t i = 0; i < parent.getChildCount(); ++i)
    names.push_back(parent.getChild(i)->getName());
  return names;
}

// A, B (with child B1), C at the top of a 3D scene.
struct Tree3d {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *a = scene.createNode("A");
  PhNode3d *b = scene.createNode("B");
  PhNode3d *b1 = b->createChild("B1");
  PhNode3d *c = scene.createNode("C");

  std::vector<std::string> top() const {
    return childNames(*scene.getRootNode());
  }
};

} // namespace

TEST(PhSceneEditsTest, TheTopmostAreInDocumentOrder) {
  Tree3d t;
  // Selected out of order, with a child of a selected node and a stranger.
  const Ids ids{t.c->getId(), t.b1->getId(), t.b->getId(), "nobody"};
  EXPECT_EQ(phTopmostSceneObjects(t.scene, ids),
            (Ids{t.b->getId(), t.c->getId()}));
}

TEST(PhSceneEditsTest, DeletingIsOneStepAndSparesTheLocked) {
  Tree3d t;
  t.c->setLocked(true);
  const Ids ids{t.a->getId(), t.b->getId(), t.b1->getId(), t.c->getId()};
  EXPECT_EQ(phDeleteSceneObjects(t.scene, &t.commands, ids), 2u);
  EXPECT_EQ(t.top(), (std::vector<std::string>{"C"}));

  t.commands.undo();
  EXPECT_EQ(t.top(), (std::vector<std::string>{"A", "B", "C"}));
  EXPECT_EQ(t.b->getChildCount(), 1u) << "the child came back with its parent";
}

TEST(PhSceneEditsTest, CopiesLandBesideTheirOriginals) {
  Tree3d t;
  const Ids copies = phDuplicateSceneObjects(t.scene, &t.commands,
                                             Ids{t.c->getId(), t.a->getId()});
  ASSERT_EQ(copies.size(), 2u);
  EXPECT_EQ(t.top(),
            (std::vector<std::string>{"A", "A (1)", "B", "C", "C (1)"}));
  // Document order, not the order they were asked for.
  EXPECT_EQ(t.scene.findObjectById(copies[0])->getName(), "A (1)");

  t.commands.undo();
  EXPECT_EQ(t.top(), (std::vector<std::string>{"A", "B", "C"}));
}

TEST(PhSceneEditsTest, ADroppedNodeGoesInAtTheTopAsOneStep) {
  Tree3d t;
  auto dropped = std::make_unique<PhNode3d>("Dropped");
  const std::string expectedId = dropped->getId();
  const std::string id =
      phInsertDroppedNode3d(t.scene, &t.commands, std::move(dropped), {}, 0);
  EXPECT_EQ(id, expectedId);
  EXPECT_EQ(t.top(), (std::vector<std::string>{"Dropped", "A", "B", "C"}));

  t.commands.undo();
  EXPECT_EQ(t.top(), (std::vector<std::string>{"A", "B", "C"}));
}

TEST(PhSceneEditsTest, ADroppedNodeGoesUnderTheNodeNamed) {
  Tree3d t;
  phInsertDroppedNode3d(t.scene, &t.commands,
                        std::make_unique<PhNode3d>("Dropped"), t.b->getId(), 0);
  EXPECT_EQ(childNames(*t.b), (std::vector<std::string>{"Dropped", "B1"}));
  // A parent that is not there is the root.
  phInsertDroppedNode3d(t.scene, &t.commands,
                        std::make_unique<PhNode3d>("Stray"), "nobody", 0);
  EXPECT_EQ(t.top().front(), "Stray");
}

TEST(PhSceneEditsTest, NothingDropsIntoASceneOfAnotherKind) {
  PhSceneComposite scene;
  EXPECT_TRUE(phInsertDroppedNode3d(scene, nullptr,
                                    std::make_unique<PhNode3d>("Dropped"), {})
                  .empty());
}

TEST(PhSceneEditsTest, ANumberedNameIsNumberedAgainNotTwice) {
  Tree3d t;
  const Ids first =
      phDuplicateSceneObjects(t.scene, nullptr, Ids{t.a->getId()});
  ASSERT_EQ(first.size(), 1u);
  phDuplicateSceneObjects(t.scene, nullptr, first);
  EXPECT_EQ(t.top(),
            (std::vector<std::string>{"A", "A (1)", "A (2)", "B", "C"}));
}

TEST(PhSceneEditsTest, APasteGoesAfterTheGivenSiblingInOrder) {
  Tree3d t;
  const std::string text =
      phCopySceneObjects(t.scene, Ids{t.b->getId(), t.c->getId()});
  ASSERT_FALSE(text.empty());

  const Ids pasted =
      phPasteSceneObjects(t.scene, &t.commands, text, {}, t.a->getId());
  ASSERT_EQ(pasted.size(), 2u);
  EXPECT_EQ(t.top(),
            (std::vector<std::string>{"A", "B (1)", "C (1)", "B", "C"}));
  auto *pastedB = dynamic_cast<PhNode3d *>(t.scene.findObjectById(pasted[0]));
  ASSERT_NE(pastedB, nullptr);
  EXPECT_EQ(pastedB->getChildCount(), 1u) << "the subtree came along";

  // Under a node, at its end.
  phPasteSceneObjects(t.scene, &t.commands, text, t.a->getId());
  EXPECT_EQ(childNames(*t.a), (std::vector<std::string>{"B", "C"}));
}

TEST(PhSceneEditsTest, ACopyOnlyGoesIntoItsKindOfScene) {
  Tree3d t;
  const std::string text = phCopySceneObjects(t.scene, Ids{t.a->getId()});
  EXPECT_TRUE(phCanPasteSceneObjects(PhScene::SceneType::Scene3D, text));
  EXPECT_FALSE(
      phCanPasteSceneObjects(PhScene::SceneType::SceneComposite, text));
  EXPECT_FALSE(phCanPasteSceneObjects(PhScene::SceneType::Scene3D, "hello"));

  PhSceneComposite other;
  EXPECT_TRUE(phPasteSceneObjects(other, nullptr, text, {}).empty());
}

TEST(PhSceneEditsTest, ParentsAndWhatCanBeSelected) {
  Tree3d t;
  EXPECT_EQ(phSceneObjectParentId(t.scene, t.a->getId()), "")
      << "the root stands for the top level";
  EXPECT_EQ(phSceneObjectParentId(t.scene, t.b1->getId()), t.b->getId());

  t.c->setFlag(PhNodeFlag::NotSelectable);
  t.a->setLocked(true);
  EXPECT_EQ(phSelectableSceneObjects(t.scene),
            (Ids{t.b->getId(), t.b1->getId()}));
}

TEST(PhSceneEditsTest, TwoDimensionalNodesToo) {
  PhSceneComposite scene;
  auto *layer =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Layer"));
  const Ids copies =
      phDuplicateSceneObjects(scene, nullptr, Ids{layer->getId()});
  ASSERT_EQ(copies.size(), 1u);
  EXPECT_EQ(scene.getRootLayer()->getChildCount(), 2u);
  EXPECT_EQ(
      phDeleteSceneObjects(scene, nullptr, Ids{layer->getId(), copies[0]}), 2u);
  EXPECT_EQ(scene.getRootLayer()->getChildCount(), 0u);
}

TEST(PhSceneEditsTest, GraphCopiesStepAsideFromTheOriginal) {
  PhGraphScene graph;
  PhCommandServer commands;
  auto value = std::make_shared<PhValueNode>();
  value->setPosition({100.0f, 50.0f});
  auto *node = graph.graph().addNode(value);

  const Ids copies =
      phDuplicateSceneObjects(graph, &commands, Ids{node->getId()});
  ASSERT_EQ(copies.size(), 1u);
  auto *copy = graph.graph().findNodeRecursive(copies[0]);
  ASSERT_NE(copy, nullptr);
  EXPECT_GT(copy->position().x(), 100.0f);
  EXPECT_GT(copy->position().y(), 50.0f);

  EXPECT_EQ(phDeleteSceneObjects(graph, &commands, copies), 1u);
  EXPECT_EQ(graph.graph().findNodeRecursive(copies[0]), nullptr);
  commands.undo();
  EXPECT_NE(graph.graph().findNodeRecursive(copies[0]), nullptr);
}

namespace {

// value -> log, plus a second value that also feeds the log, outside the copy.
struct LinkedGraph {
  PhGraphScene graph;
  PhCommandServer commands;
  PhGraphNode *value = graph.graph().addNode(std::make_shared<PhValueNode>());
  PhGraphNode *log = graph.graph().addNode(std::make_shared<PhLogNode>());
  PhGraphNode *outside = graph.graph().addNode(std::make_shared<PhValueNode>());

  LinkedGraph() {
    graph.graph().connect(value->getOutputs()[0], log->getInputs()[0]);
    graph.graph().connect(outside->getOutputs()[0], log->getInputs()[0]);
  }

  // Whether some connection runs from a node of `from` to a node of `to`.
  bool linked(const std::string &from, const std::string &to) const {
    for (auto *c : graph.graph().getConnections())
      if (c->fromPort() && c->toPort() &&
          c->fromPort()->getNode()->getId() == from &&
          c->toPort()->getNode()->getId() == to)
        return true;
    return false;
  }
};

} // namespace

TEST(PhSceneEditsTest, GraphCopiesKeepTheLinksAmongThemselves) {
  LinkedGraph g;
  const size_t before = g.graph.graph().getConnections().size();
  const Ids copies = phDuplicateSceneObjects(
      g.graph, &g.commands, Ids{g.value->getId(), g.log->getId()});
  ASSERT_EQ(copies.size(), 2u);
  EXPECT_TRUE(g.linked(copies[0], copies[1])) << "the copies are joined";
  EXPECT_FALSE(g.linked(g.outside->getId(), copies[1]))
      << "a link from outside the copy stays with the original";
  EXPECT_TRUE(g.linked(g.value->getId(), g.log->getId()))
      << "the originals keep theirs";
  EXPECT_EQ(g.graph.graph().getConnections().size(), before + 1);

  g.commands.undo();
  EXPECT_EQ(g.graph.graph().findNodeRecursive(copies[0]), nullptr);
  EXPECT_EQ(g.graph.graph().getConnections().size(), before)
      << "one step to undo";
}

TEST(PhSceneEditsTest, AGraphPasteBringsItsLinks) {
  LinkedGraph g;
  const std::string text =
      phCopySceneObjects(g.graph, Ids{g.value->getId(), g.log->getId()});
  PhGraphScene other;
  const Ids pasted = phPasteSceneObjects(other, nullptr, text, {});
  ASSERT_EQ(pasted.size(), 2u);
  ASSERT_EQ(other.graph().getConnections().size(), 1u);
  EXPECT_EQ(other.graph().getConnections()[0]->fromPort()->getNode()->getId(),
            pasted[0]);
  // Pasted twice, the two copies are separate graphs.
  phPasteSceneObjects(other, nullptr, text, {});
  EXPECT_EQ(other.graph().getConnections().size(), 2u);
}

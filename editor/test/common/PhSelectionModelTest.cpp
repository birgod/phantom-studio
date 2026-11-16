#include "common/PhSelectionModel.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "common/PhSelectionSet.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

namespace {

using Ids = std::vector<std::string>;
using Kind = PhSelectionModel::Kind;

void apply(PhSelectionSet &set, PhSelectOp op, Ids ids) { set.apply(op, ids); }

} // namespace

TEST(PhSelectionSet, AClickReplacesAndBecomesActive) {
  PhSelectionSet set;
  apply(set, PhSelectOp::Replace, {"a"});
  apply(set, PhSelectOp::Replace, {"b"});
  EXPECT_EQ(set.ids(), Ids{"b"});
  EXPECT_EQ(set.active(), "b");
  EXPECT_EQ(set.anchor(), "b");
}

TEST(PhSelectionSet, ToggleAddsThenRemoves) {
  PhSelectionSet set("a");
  apply(set, PhSelectOp::Toggle, {"b"});
  EXPECT_EQ(set.ids(), (Ids{"a", "b"}));
  EXPECT_EQ(set.active(), "b");

  apply(set, PhSelectOp::Toggle, {"b"});
  EXPECT_EQ(set.ids(), Ids{"a"});
  // The remaining object takes over; the anchor stays where the user clicked.
  EXPECT_EQ(set.active(), "a");
  EXPECT_EQ(set.anchor(), "b");
}

TEST(PhSelectionSet, AMarqueeKeepsTheActiveObjectWhenItSurvives) {
  PhSelectionSet set("b");
  apply(set, PhSelectOp::Add, {"a", "b", "c"});
  EXPECT_EQ(set.ids(), (Ids{"b", "a", "c"}));
  EXPECT_EQ(set.active(), "b");

  apply(set, PhSelectOp::Replace, {"x", "y"});
  EXPECT_EQ(set.active(), "y");
}

TEST(PhSelectionSet, ARangeRunsFromTheAnchorInEitherDirection) {
  const Ids order{"a", "b", "c", "d", "e"};
  PhSelectionSet set("b");
  set.selectRange("d", order, false);
  EXPECT_EQ(set.ids(), (Ids{"b", "c", "d"}));
  EXPECT_EQ(set.active(), "d");
  EXPECT_EQ(set.anchor(), "b");

  // Dragging the range out again starts from the same anchor.
  set.selectRange("a", order, false);
  EXPECT_EQ(set.ids(), (Ids{"a", "b"}));
}

TEST(PhSelectionSet, AnAdditiveRangeKeepsWhatWasSelected) {
  const Ids order{"a", "b", "c", "d", "e"};
  PhSelectionSet set("e");
  apply(set, PhSelectOp::Toggle, {"a"});
  set.selectRange("c", order, true);
  EXPECT_EQ(set.ids(), (Ids{"e", "a", "b", "c"}));
}

TEST(PhSelectionSet, ARangeWithoutAnAnchorIsAClick) {
  PhSelectionSet set;
  set.selectRange("c", Ids{"a", "b", "c"}, false);
  EXPECT_EQ(set.ids(), Ids{"c"});
  EXPECT_EQ(set.anchor(), "c");
}

TEST(PhSelectionSet, RemovingLeavesTheCursorsAlone) {
  PhSelectionSet set("a");
  apply(set, PhSelectOp::Toggle, {"b"});
  apply(set, PhSelectOp::Toggle, {"c"});
  apply(set, PhSelectOp::Remove, {"a"});
  EXPECT_EQ(set.ids(), (Ids{"b", "c"}));
  EXPECT_EQ(set.active(), "c");
  EXPECT_EQ(set.anchor(), "c");

  apply(set, PhSelectOp::Remove, {"c"});
  EXPECT_EQ(set.active(), "b");
}

// A renamed file is still the selected one: the set follows it, cursors too.
TEST(PhSelectionSet, ARemapKeepsTheSelectionUnderNewNames) {
  PhSelectionSet set("a");
  apply(set, PhSelectOp::Toggle, {"b"});
  set.remap([](const std::string &id) { return id == "b" ? "B" : id; });
  EXPECT_EQ(set.ids(), (Ids{"a", "B"}));
  EXPECT_EQ(set.active(), "B");
  EXPECT_EQ(set.anchor(), "B");
}

TEST(PhSelectionModel, PicksOfAnotherSceneOrKindReplaceTheSet) {
  PhSelectionModel model;
  const Ids a{"a"}, b{"b"}, g{"g"};
  model.pick(Kind::Node, "s1", a, PhSelectOp::Replace);
  model.pick(Kind::Node, "s1", b, PhSelectOp::Toggle);
  EXPECT_EQ(model.current().objectIds(), (Ids{"a", "b"}));

  model.pick(Kind::Node, "s2", a, PhSelectOp::Toggle);
  EXPECT_EQ(model.sceneId(), "s2");
  EXPECT_EQ(model.current().objectIds(), Ids{"a"});

  model.pick(Kind::GraphNode, "s2", g, PhSelectOp::Add);
  EXPECT_EQ(model.kind(), Kind::GraphNode);
  EXPECT_EQ(model.current().objectIds(), Ids{"g"});
}

TEST(PhSelectionModel, EmptyPicksSelectTheSceneOnlyWhenReplacing) {
  PhSelectionModel model;
  const Ids a{"a"};
  model.pick(Kind::Node, "s", a, PhSelectOp::Replace);

  model.pick(Kind::Node, "s", {}, PhSelectOp::Add);
  EXPECT_EQ(model.kind(), Kind::Node);

  // Ctrl+clicking the last object away is a click on empty space.
  model.pick(Kind::Node, "s", a, PhSelectOp::Toggle);
  EXPECT_EQ(model.kind(), Kind::Scene);
  EXPECT_EQ(model.sceneId(), "s");

  model.pick(Kind::Node, "s", a, PhSelectOp::Replace);
  model.pick(Kind::Node, "s", {}, PhSelectOp::Replace);
  EXPECT_EQ(model.kind(), Kind::Scene);
}

TEST(PhSelectionModel, MovingOnlyTheAnchorIsNotAChange) {
  PhSelectionModel model;
  const Ids a{"a"}, b{"b"};
  model.pick(Kind::Node, "s", a, PhSelectOp::Replace);
  model.pick(Kind::Node, "s", b, PhSelectOp::Add);

  int changes = 0;
  QObject::connect(&model, &PhSelectionModel::changed, [&] { ++changes; });
  // Re-adding the active object changes nothing but the anchor.
  model.pick(Kind::Node, "s", b, PhSelectOp::Add);
  EXPECT_EQ(changes, 0);
  model.pick(Kind::Node, "s", a, PhSelectOp::Add);
  EXPECT_EQ(changes, 1);
  EXPECT_EQ(model.activeId(), "a");
}

TEST(PhSelectionModel, ARangeUsesTheAnchorOfTheLastClick) {
  PhSelectionModel model;
  const Ids b{"b"};
  const Ids order{"a", "b", "c", "d"};
  model.pick(Kind::Node, "s", b, PhSelectOp::Replace);
  model.pickRange(Kind::Node, "s", "d", order, false);
  EXPECT_EQ(model.current().objectIds(), (Ids{"b", "c", "d"}));
  EXPECT_EQ(model.activeId(), "d");
}

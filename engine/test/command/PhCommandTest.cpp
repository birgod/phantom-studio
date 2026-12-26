#include <command/PhCommandFollower.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhRemoveComponentCommand.hpp>
#include <command/node/PhCreateNodeCommand.hpp>
#include <command/node/PhDeleteNodeCommand.hpp>
#include <command/node/PhInsertNodeCommand.hpp>
#include <command/node/PhMoveNodeCommand.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

struct CounterCommand : public PhCommand {
  int *value;
  int delta;
  CounterCommand(int *v, int d) : value(v), delta(d) {}
  void execute() override { *value += delta; }
  void undo() override { *value -= delta; }
  std::string name() const override { return "Counter"; }
};

class CountingNode3d : public PhNode3d {
public:
  inline static int destroyed = 0;

  using PhNode3d::PhNode3d;
  ~CountingNode3d() override { ++destroyed; }
};

PhVariant vec3(float x, float y, float z) {
  return PhVariant(std::make_shared<PhVector3f>(x, y, z));
}

} // namespace

// ============================================================================
// PhCommandServer core
// ============================================================================

TEST(PhCommandServerTest, ExecuteUndoRedo) {
  PhCommandServer cs;
  int v = 0;
  cs.execute(std::make_unique<CounterCommand>(&v, 5));
  EXPECT_EQ(v, 5);
  EXPECT_TRUE(cs.canUndo());
  EXPECT_FALSE(cs.canRedo());

  cs.undo();
  EXPECT_EQ(v, 0);
  EXPECT_FALSE(cs.canUndo());
  EXPECT_TRUE(cs.canRedo());

  cs.redo();
  EXPECT_EQ(v, 5);
}

TEST(PhCommandServerTest, RedoHistoryDiscardedOnNewCommand) {
  PhCommandServer cs;
  int v = 0;
  cs.execute(std::make_unique<CounterCommand>(&v, 1));
  cs.execute(std::make_unique<CounterCommand>(&v, 1));
  cs.undo(); // v == 1, one redo available
  EXPECT_TRUE(cs.canRedo());

  cs.execute(std::make_unique<CounterCommand>(&v, 10)); // discards redo
  EXPECT_FALSE(cs.canRedo());
  EXPECT_EQ(v, 11);
  EXPECT_EQ(cs.historyNames().size(), 2u);
}

TEST(PhCommandServerTest, GroupIsOneUndoStep) {
  PhCommandServer cs;
  int v = 0;
  cs.beginGroup("Batch");
  cs.execute(std::make_unique<CounterCommand>(&v, 2));
  cs.execute(std::make_unique<CounterCommand>(&v, 3));
  cs.endGroup();
  EXPECT_EQ(v, 5);
  EXPECT_EQ(cs.historyNames().size(), 1u);

  cs.undo();
  EXPECT_EQ(v, 0);
  cs.redo();
  EXPECT_EQ(v, 5);
}

TEST(PhCommandServerTest, HistoryTrimmedToLimit) {
  PhCommandServer cs;
  int v = 0;
  for (int i = 0; i < 250; ++i)
    cs.execute(std::make_unique<CounterCommand>(&v, 1));
  EXPECT_EQ(cs.historyNames().size(), 200u);
  EXPECT_EQ(cs.cursorPosition(), 200u);
}

TEST(PhCommandServerTest, HistoryCallbackCanQueryServer) {
  PhCommandServer cs;
  int v = 0;
  bool callbackRan = false;

  cs.historyChanged().connect([&](const PhHistoryChangedEvent &) {
    callbackRan = true;
    EXPECT_TRUE(cs.canUndo());
    EXPECT_EQ(cs.historyNames().size(), 1u);
  });

  cs.execute(std::make_unique<CounterCommand>(&v, 1));

  EXPECT_TRUE(callbackRan);
}

TEST(PhCommandServerTest, SerializesConcurrentExecuteCalls) {
  PhCommandServer cs;
  int v = 0;
  std::vector<std::thread> threads;

  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&]() {
      for (int i = 0; i < 25; ++i)
        cs.execute(std::make_unique<CounterCommand>(&v, 1));
    });
  }
  for (auto &thread : threads)
    thread.join();

  EXPECT_EQ(v, 100);
  EXPECT_EQ(cs.historyNames().size(), 100u);
  EXPECT_EQ(cs.cursorPosition(), 100u);
}

namespace {

struct ThreadRecordingCommand : public PhCommand {
  std::vector<std::thread::id> *threads;
  explicit ThreadRecordingCommand(std::vector<std::thread::id> *t)
      : threads(t) {}
  void execute() override { threads->push_back(std::this_thread::get_id()); }
  void undo() override { threads->push_back(std::this_thread::get_id()); }
  std::string name() const override { return "Record"; }
};

} // namespace

// A command executed on a thread that owns what it edits is undone and redone
// there, whichever thread asks.
TEST(PhCommandServerTest, UndoRedoRunWhereTheCommandWasExecuted) {
  PhCommandServer cs;
  std::vector<std::thread::id> threads;
  std::thread::id owner;
  int dispatched = 0;
  auto dispatch = std::make_shared<const PhCommandDispatch>(
      [&](const std::function<void()> &work) {
        ++dispatched;
        if (std::this_thread::get_id() == owner) {
          work();
          return;
        }
        std::thread([&] { work(); }).join();
      });

  std::thread([&] {
    owner = std::this_thread::get_id();
    PhCommandDispatchScope scope(dispatch);
    cs.execute(std::make_unique<ThreadRecordingCommand>(&threads));
  }).join();
  // Outside any scope a command runs where it is asked to.
  int v = 0;
  cs.execute(std::make_unique<CounterCommand>(&v, 1));
  cs.undo();
  EXPECT_EQ(v, 0);
  EXPECT_EQ(dispatched, 1);
  cs.undo();
  cs.redo();

  ASSERT_EQ(threads.size(), 3u);
  EXPECT_EQ(threads[0], owner);
  EXPECT_NE(threads[1], std::this_thread::get_id());
  EXPECT_NE(threads[2], std::this_thread::get_id());
  EXPECT_EQ(dispatched, 3);
}

// The thread an undo waits for may be executing a command of its own: the
// history is not held while the undone command runs.
TEST(PhCommandServerTest, UndoDoesNotHoldHistoryWhileItsCommandRuns) {
  PhCommandServer cs;
  int v = 0;
  auto dispatch = std::make_shared<const PhCommandDispatch>(
      [&](const std::function<void()> &work) {
        if (v == 0) {
          work(); // the first execute, on the owning thread
          return;
        }
        std::thread([&] {
          cs.execute(std::make_unique<CounterCommand>(&v, 10));
          work();
        }).join();
      });
  {
    PhCommandDispatchScope scope(dispatch);
    cs.execute(std::make_unique<CounterCommand>(&v, 1));
  }

  cs.undo();
  EXPECT_EQ(v, 10);
  // The edit made meanwhile took the undone one's place in the history.
  EXPECT_FALSE(cs.canRedo());
  EXPECT_EQ(cs.historyNames().size(), 1u);
  cs.undo();
  EXPECT_EQ(v, 0);
}

namespace {

// Asks the server something as it goes, as a command holding a node does when
// the node's teardown reaches back into the editor.
struct QueryingOnDestroyCommand : public PhCommand {
  PhCommandServer *server;
  int *destroyed;
  QueryingOnDestroyCommand(PhCommandServer *s, int *d)
      : server(s), destroyed(d) {}
  ~QueryingOnDestroyCommand() override {
    server->canUndo();
    ++*destroyed;
  }
  void execute() override {}
  void undo() override {}
  std::string name() const override { return "Query"; }
};

} // namespace

// Commands the history lets go of -- past the limit, replaced by a new edit,
// cleared -- are destroyed with the history's lock let go of.
TEST(PhCommandServerTest, ReleasedCommandsAreDestroyedOutsideTheLock) {
  PhCommandServer cs;
  int destroyed = 0;
  int v = 0;
  cs.execute(std::make_unique<QueryingOnDestroyCommand>(&cs, &destroyed));
  for (int i = 0; i < 200; ++i)
    cs.execute(std::make_unique<CounterCommand>(&v, 1));
  EXPECT_EQ(destroyed, 1);

  cs.execute(std::make_unique<QueryingOnDestroyCommand>(&cs, &destroyed));
  cs.undo();
  cs.execute(std::make_unique<CounterCommand>(&v, 1));
  EXPECT_EQ(destroyed, 2);

  cs.execute(std::make_unique<QueryingOnDestroyCommand>(&cs, &destroyed));
  cs.clear();
  EXPECT_EQ(destroyed, 3);
}

// A closed scene's steps leave the history, and what they held goes then; a
// step that also edited another scene keeps that part.
TEST(PhCommandServerTest, ForgetDropsWhatRanThroughADispatch) {
  PhCommandServer cs;
  auto closing = std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &work) { work(); });
  auto staying = std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &work) { work(); });
  int closingValue = 0;
  int stayingValue = 0;
  int destroyed = 0;

  {
    PhCommandDispatchScope scope(closing);
    cs.execute(std::make_unique<QueryingOnDestroyCommand>(&cs, &destroyed));
  }
  {
    PhCommandDispatchScope scope(staying);
    cs.execute(std::make_unique<CounterCommand>(&stayingValue, 1));
  }
  cs.beginGroup("Both");
  {
    PhCommandDispatchScope scope(closing);
    cs.execute(std::make_unique<CounterCommand>(&closingValue, 10));
  }
  {
    PhCommandDispatchScope scope(staying);
    cs.execute(std::make_unique<CounterCommand>(&stayingValue, 10));
  }
  cs.endGroup();
  {
    PhCommandDispatchScope scope(closing);
    cs.execute(std::make_unique<CounterCommand>(&closingValue, 100));
  }
  cs.undo(); // one undone step of the closing scene, behind the cursor

  cs.forget(*closing);
  EXPECT_EQ(destroyed, 1);
  EXPECT_EQ(cs.historyNames(), (std::vector<std::string>{"Counter", "Both"}));
  EXPECT_EQ(cs.cursorPosition(), 2u);
  EXPECT_FALSE(cs.canRedo());

  cs.undo();
  EXPECT_EQ(stayingValue, 1);
  EXPECT_EQ(closingValue, 10); // its part of "Both" is gone
  cs.undo();
  EXPECT_EQ(stayingValue, 0);
}

// A scene that edited nothing closes: the history is the same afterwards.
// (It once moved every entry out on the way to finding none to drop, and
// left the history all empty entries -- the next look at it read a null
// command, which crashed the editor's history panel.)
TEST(PhCommandServerTest, ForgettingASceneThatEditedNothingKeepsTheHistory) {
  PhCommandServer cs;
  auto other = std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &work) { work(); });
  auto closing = std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &work) { work(); });
  int value = 0;
  {
    PhCommandDispatchScope scope(other);
    cs.execute(std::make_unique<CounterCommand>(&value, 1));
    cs.execute(std::make_unique<CounterCommand>(&value, 2));
  }
  cs.execute(std::make_unique<CounterCommand>(&value, 4)); // no scene's
  cs.forget(*closing);
  EXPECT_EQ(cs.historyNames(),
            (std::vector<std::string>{"Counter", "Counter", "Counter"}));
  EXPECT_EQ(cs.cursorPosition(), 3u);
  cs.undo();
  cs.undo();
  EXPECT_EQ(value, 1);
}

// ============================================================================
// PhSetPropertyCommand
// ============================================================================

TEST(PhSetPropertyCommandTest, SetsAndUndoesReflectedProperty) {
  PhNode3d node("N");
  node.transform().setPosition(PhVector3f(1, 2, 3));

  PhSetPropertyCommand cmd(&node, "position", vec3(10, 20, 30));
  cmd.execute();
  EXPECT_FLOAT_EQ(node.transform().position().x(), 10);
  EXPECT_FLOAT_EQ(node.transform().position().z(), 30);

  cmd.undo();
  EXPECT_FLOAT_EQ(node.transform().position().x(), 1);
  EXPECT_FLOAT_EQ(node.transform().position().z(), 3);
}

TEST(PhSetPropertyCommandTest, SetsInheritedBaseProperty) {
  PhNode3d node("Old");
  PhSetPropertyCommand cmd(&node, "name", PhVariant(std::string("New")));
  cmd.execute();
  EXPECT_EQ(node.name(), "New");
  cmd.undo();
  EXPECT_EQ(node.name(), "Old");
}

TEST(PhSetPropertyCommandTest, ExplicitOldNewConstructor) {
  PhNode3d node("N");
  node.transform().setPosition(PhVector3f(5, 5, 5)); // already "applied" value
  // Built after a live edit: old=origin, new=current.
  PhSetPropertyCommand cmd(&node, "position", vec3(0, 0, 0), vec3(5, 5, 5));
  cmd.undo();
  EXPECT_FLOAT_EQ(node.transform().position().x(), 0);
  cmd.execute();
  EXPECT_FLOAT_EQ(node.transform().position().x(), 5);
}

TEST(PhSetPropertyCommandTest, MergeBoundary) {
  PhCommandServer cs;
  PhNode3d node("N");

  // mergeKey 0 -> distinct steps
  cs.execute(
      std::make_unique<PhSetPropertyCommand>(&node, "position", vec3(1, 0, 0)));
  cs.execute(
      std::make_unique<PhSetPropertyCommand>(&node, "position", vec3(2, 0, 0)));
  EXPECT_EQ(cs.historyNames().size(), 2u);

  PhCommandServer cs2;
  PhNode3d node2("N2");
  // same nonzero mergeKey -> merged into one step
  cs2.execute(std::make_unique<PhSetPropertyCommand>(&node2, "position",
                                                     vec3(1, 0, 0), 7));
  cs2.execute(std::make_unique<PhSetPropertyCommand>(&node2, "position",
                                                     vec3(9, 0, 0), 7));
  EXPECT_EQ(cs2.historyNames().size(), 1u);
  EXPECT_FLOAT_EQ(node2.transform().position().x(), 9);
  cs2.undo();
  EXPECT_FLOAT_EQ(node2.transform().position().x(), 0);
}

// A material dropped in the 3D view is recorded this way: the whole list,
// handed over as the reflected vector it is.
TEST(PhSetPropertyCommandTest, SetsAndUndoesAMaterialList) {
  using Materials = std::vector<std::shared_ptr<PhMaterial3dResource>>;
  auto kept = std::make_shared<PhUnlitMaterial3dResource>();
  auto before = std::make_shared<PhUnlitMaterial3dResource>();
  auto after = std::make_shared<PhUnlitMaterial3dResource>();
  PhMeshRendererComponent3d renderer;
  renderer.setMaterials({kept, before});

  PhCommandServer cs;
  cs.execute(std::make_unique<PhSetPropertyCommand>(
      &renderer, "materials",
      PhVariant(std::make_shared<Materials>(Materials{kept, after}))));
  EXPECT_EQ(renderer.materials(), (Materials{kept, after}));
  cs.undo();
  EXPECT_EQ(renderer.materials(), (Materials{kept, before}));
}

TEST(PhSetPropertyCommandTest, SafeWhenTargetDestroyed) {
  auto node = std::make_unique<PhNode3d>("N");
  PhSetPropertyCommand cmd(node.get(), "position", vec3(1, 1, 1));
  node.reset(); // destroy target
  // Must not crash; commands become no-ops.
  cmd.execute();
  cmd.undo();
  SUCCEED();
}

TEST(PhSetPropertyCommandTest, AfterApplyRunsOnExecuteUndoRedo) {
  PhCommandServer cs;
  PhNode3d node("Old");
  int applyCount = 0;

  cs.execute(std::make_unique<PhSetPropertyCommand>(
      &node, "name", PhVariant(std::string("New")), 0,
      [&applyCount, &node](PhObject *object) {
        EXPECT_EQ(object, &node);
        ++applyCount;
      }));
  EXPECT_EQ(node.name(), "New");
  EXPECT_EQ(applyCount, 1);

  cs.undo();
  EXPECT_EQ(node.name(), "Old");
  EXPECT_EQ(applyCount, 2);

  cs.redo();
  EXPECT_EQ(node.name(), "New");
  EXPECT_EQ(applyCount, 3);
}

TEST(PhPropertyEditSessionTest, AfterApplySurvivesCommittedGestureUndoRedo) {
  PhCommandServer cs;
  PhPropertyEditSession session;
  PhNode3d node("Old");
  int applyCount = 0;
  auto afterApply = [&applyCount, &node](PhObject *object) {
    EXPECT_EQ(object, &node);
    ++applyCount;
  };

  session.begin();
  session.apply(&cs, &node, "name", PhVariant(std::string("Live")), afterApply);
  EXPECT_EQ(node.name(), "Live");
  EXPECT_EQ(applyCount, 1);

  session.end(&cs);
  EXPECT_EQ(node.name(), "Live");
  EXPECT_EQ(applyCount, 2);

  cs.undo();
  EXPECT_EQ(node.name(), "Old");
  EXPECT_EQ(applyCount, 3);

  cs.redo();
  EXPECT_EQ(node.name(), "Live");
  EXPECT_EQ(applyCount, 4);
}

// ============================================================================
// Structural commands (templated on node type)
// ============================================================================

TEST(PhStructuralCommandTest, CreateNodeUndoRedo) {
  PhNode3d root("Root");
  PhCreateNodeCommand cmd(&root, "Child");
  cmd.execute();
  EXPECT_EQ(root.childCount(), 1u);
  EXPECT_EQ(cmd.createdNode()->name(), "Child");

  cmd.undo();
  EXPECT_EQ(root.childCount(), 0u);
  cmd.execute();
  EXPECT_EQ(root.childCount(), 1u);
}

TEST(PhStructuralCommandTest, DeleteNodeRestoresAtIndex) {
  PhNode3d root("Root");
  auto aOwned = std::make_unique<PhNode3d>("A");
  auto *a = aOwned.get();
  auto bOwned = std::make_unique<PhNode3d>("B");
  auto *b = bOwned.get();
  auto cOwned = std::make_unique<PhNode3d>("C");
  auto *c = cOwned.get();
  root.addChild(std::move(aOwned));
  root.addChild(std::move(bOwned));
  root.addChild(std::move(cOwned));

  PhDeleteNodeCommand cmd(b);
  cmd.execute();
  EXPECT_EQ(root.childCount(), 2u);

  cmd.undo();
  ASSERT_EQ(root.childCount(), 3u);
  EXPECT_EQ(root.getChild(1)->name(), "B"); // restored at original index
}

TEST(PhStructuralCommandTest, DeleteNodeCommandDoesNotDeleteRestoredNode) {
  CountingNode3d::destroyed = 0;
  PhNode3d root("Root");
  auto *node = root.addChild(std::make_unique<CountingNode3d>("Restored"));

  {
    PhDeleteNodeCommand cmd(node);
    cmd.execute();
    cmd.undo();
  }

  EXPECT_EQ(CountingNode3d::destroyed, 0);
  ASSERT_EQ(root.childCount(), 1u);
  EXPECT_EQ(root.getChild(0), node);

  root.takeChild(node);
  EXPECT_EQ(CountingNode3d::destroyed, 1);
}

TEST(PhStructuralCommandTest, DeleteNodeCommandOwnsDeletedNode) {
  CountingNode3d::destroyed = 0;
  PhNode3d root("Root");
  auto *node = root.addChild(std::make_unique<CountingNode3d>("Deleted"));

  {
    PhDeleteNodeCommand cmd(node);
    cmd.execute();
    EXPECT_EQ(root.childCount(), 0u);
  }

  EXPECT_EQ(CountingNode3d::destroyed, 1);
}

// Delete, undo, and the node goes some other way (its scene closed, a script):
// redo has nothing to delete and must not reach the freed node.
TEST(PhStructuralCommandTest, DeleteNodeRedoSkipsNodeDestroyedElsewhere) {
  PhNode3d root("Root");
  auto *node = root.addChild(std::make_unique<PhNode3d>("Gone"));

  PhDeleteNodeCommand cmd(node);
  cmd.execute();
  cmd.undo();
  root.takeChild(node);

  cmd.execute();
  cmd.undo();
  EXPECT_EQ(root.childCount(), 0u);
}

// Stopping play rewinds the scene, which may rebuild a node as a new object
// under the same id: redo deletes that one.
TEST(PhStructuralCommandTest, DeleteNodeRedoFindsNodeRebuiltUnderItsId) {
  PhNode3d root("Root");
  auto *node = root.addChild(std::make_unique<PhNode3d>("Rebuilt"));
  const std::string id = node->id();

  PhDeleteNodeCommand cmd(node);
  cmd.execute();
  cmd.undo();
  root.takeChild(node);
  auto rebuiltOwned = std::make_unique<PhNode3d>("Rebuilt");
  auto *rebuilt = rebuiltOwned.get();
  rebuilt->setId(id);
  root.addChild(std::move(rebuiltOwned));

  cmd.execute();
  EXPECT_EQ(root.childCount(), 0u);
  cmd.undo();
  ASSERT_EQ(root.childCount(), 1u);
  EXPECT_EQ(root.getChild(0), rebuilt);
}

// Deleted during play, then play stopped and the rewind rebuilt it: undo does
// not put a second node under the same id beside it.
TEST(PhStructuralCommandTest, DeleteNodeUndoKeepsTheRebuiltNode) {
  CountingNode3d::destroyed = 0;
  PhNode3d root("Root");
  auto *node = root.addChild(std::make_unique<CountingNode3d>("Played"));
  const std::string id = node->id();

  PhDeleteNodeCommand cmd(node);
  cmd.execute();
  auto rebuiltOwned = std::make_unique<PhNode3d>("Played");
  auto *rebuilt = rebuiltOwned.get();
  rebuilt->setId(id);
  root.addChild(std::move(rebuiltOwned));

  cmd.undo();
  ASSERT_EQ(root.childCount(), 1u);
  EXPECT_EQ(root.getChild(0), rebuilt);
  EXPECT_EQ(CountingNode3d::destroyed, 1);
  cmd.execute();
  EXPECT_EQ(root.childCount(), 0u);
}

// Inserted before play; play deleted it and stopping rebuilt it: undo takes the
// rebuilt one out.
TEST(PhStructuralCommandTest, InsertNodeUndoFindsNodeRebuiltUnderItsId) {
  PhNode3d root("Root");
  auto node = std::make_unique<PhNode3d>("Added");
  auto *inserted = node.get();
  const std::string id = node->id();

  PhInsertNodeCommand cmd(&root, std::move(node));
  cmd.execute();
  root.takeChild(inserted);
  auto rebuiltOwned = std::make_unique<PhNode3d>("Added");
  auto *rebuilt = rebuiltOwned.get();
  rebuilt->setId(id);
  root.addChild(std::move(rebuiltOwned));

  cmd.undo();
  EXPECT_EQ(root.childCount(), 0u);
  cmd.execute();
  ASSERT_EQ(root.childCount(), 1u);
  EXPECT_EQ(root.getChild(0), rebuilt);
}

// Undone during play, then stopping rebuilt it: redo does not put a second
// node under the same id beside it.
TEST(PhStructuralCommandTest, InsertNodeRedoKeepsTheRebuiltNode) {
  CountingNode3d::destroyed = 0;
  PhNode3d root("Root");
  auto node = std::make_unique<CountingNode3d>("Added");
  const std::string id = node->id();

  PhInsertNodeCommand cmd(&root, std::move(node));
  cmd.execute();
  cmd.undo();
  auto rebuiltOwned = std::make_unique<PhNode3d>("Added");
  auto *rebuilt = rebuiltOwned.get();
  rebuilt->setId(id);
  root.addChild(std::move(rebuiltOwned));

  cmd.execute();
  ASSERT_EQ(root.childCount(), 1u);
  EXPECT_EQ(root.getChild(0), rebuilt);
  EXPECT_EQ(CountingNode3d::destroyed, 1);
  cmd.undo();
  EXPECT_EQ(root.childCount(), 0u);
}

TEST(PhStructuralCommandTest, MoveNodeReparentsAndUndoes) {
  PhNode3d root("Root");
  auto parentAOwned = std::make_unique<PhNode3d>("A");
  auto *parentA = parentAOwned.get();
  auto parentBOwned = std::make_unique<PhNode3d>("B");
  auto *parentB = parentBOwned.get();
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  root.addChild(std::move(parentAOwned));
  root.addChild(std::move(parentBOwned));
  parentA->addChild(std::move(childOwned));

  PhMoveNodeCommand cmd(child, parentB, 0);
  cmd.execute();
  EXPECT_EQ(child->parent(), parentB);
  cmd.undo();
  EXPECT_EQ(child->parent(), parentA);
}

TEST(PhStructuralCommandTest, InsertPrebuiltNode) {
  PhNode3d root("Root");
  auto node = std::make_unique<PhNode3d>("Pre");
  PhInsertNodeCommand cmd(&root, std::move(node), "Add");
  cmd.execute();
  EXPECT_EQ(root.childCount(), 1u);
  cmd.undo();
  EXPECT_EQ(root.childCount(), 0u);
  cmd.execute();
  EXPECT_EQ(root.childCount(), 1u);
}

namespace {
class DummyComponent3d : public PhComponent3d {};
class DummyLayerComponent : public PhLayerComponent {};
} // namespace

TEST(PhStructuralCommandTest, AddRemoveComponent3d) {
  PhNode3d node("N");
  auto comp = std::make_shared<DummyComponent3d>();

  PhAddComponentCommand add(&node, comp);
  add.execute();
  EXPECT_EQ(node.allComponents().size(), 1u);
  add.undo();
  EXPECT_EQ(node.allComponents().size(), 0u);
  add.execute();
  EXPECT_EQ(node.allComponents().size(), 1u);

  PhRemoveComponentCommand rem(&node, 0);
  rem.execute();
  EXPECT_EQ(node.allComponents().size(), 0u);
  rem.undo();
  EXPECT_EQ(node.allComponents().size(), 1u);
}

TEST(PhStructuralCommandTest, AddComponentTakesALayerComponent) {
  PhLayer node("N");
  auto comp = std::make_shared<DummyLayerComponent>();
  PhAddComponentCommand add(&node, comp);
  add.execute();
  EXPECT_EQ(node.allComponents().size(), 1u);
  add.undo();
  EXPECT_EQ(node.allComponents().size(), 0u);
}

TEST(PhValueEqualsTest, ScalarsAndVectors) {
  // Scalars
  EXPECT_TRUE(
      PhReflectionArchive::valueEquals(PhVariant(3.0f), PhVariant(3.0f)));
  EXPECT_FALSE(
      PhReflectionArchive::valueEquals(PhVariant(3.0f), PhVariant(4.0f)));
  EXPECT_TRUE(PhReflectionArchive::valueEquals(PhVariant(std::string("a")),
                                               PhVariant(std::string("a"))));
  // Class types (shared_ptr-held) compared by value, not pointer identity.
  EXPECT_TRUE(PhReflectionArchive::valueEquals(
      PhVariant(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f)),
      PhVariant(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f))));
  EXPECT_FALSE(PhReflectionArchive::valueEquals(
      PhVariant(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f)),
      PhVariant(std::make_shared<PhVector3f>(1.0f, 2.0f, 4.0f))));
}

TEST(PhSetPropertyCommandTest, Works2dNode) {
  PhLayer node("N");
  PhSetPropertyCommand cmd(&node, "position",
                           PhVariant(std::make_shared<PhVector2f>(3.0f, 4.0f)));
  cmd.execute();
  EXPECT_FLOAT_EQ(node.position().x(), 3.0f);
  cmd.undo();
  EXPECT_FLOAT_EQ(node.position().x(), 0.0f);
}

// ============================================================================
// PhCommandFollower
// ============================================================================

namespace {

// Counts each x that a node is given, and what it was.
struct CountingFollower : PhCommandFollower {
  int count = 0;
  int asked = 0;
  std::vector<float> before;

  bool follows(PhObject &, std::string_view property) override {
    return property == "position";
  }
  std::unique_ptr<PhCommand> after(const PhCommand &done) override {
    ++asked;
    int edits = 0;
    done.forEachEdit([&](PhObject &object, const std::string &property,
                         const PhVariant &was, const PhVariant &) {
      if (!follows(object, property))
        return;
      ++edits;
      before.push_back(was.getAs<PhVector3f>()->x());
    });
    return edits ? std::make_unique<CounterCommand>(&count, edits) : nullptr;
  }
};

} // namespace

// What it adds is of the step it follows: one undo and one redo for both.
TEST(PhCommandFollowerTest, WhatItAddsIsOfTheSameStep) {
  PhCommandServer cs;
  const auto follower = std::make_shared<CountingFollower>();
  cs.setFollower(follower);
  PhNode3d a, b;
  const auto place = [&](PhNode3d &node, float x, uint64_t mergeKey = 0) {
    cs.execute(std::make_unique<PhSetPropertyCommand>(
        &node, "position", vec3(x, 0.0f, 0.0f), mergeKey));
  };
  place(a, 1.0f);
  EXPECT_EQ(follower->asked, 0) << "no scene is this thread's";

  const PhCommandDispatchScope scope(std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &run) { run(); }));
  place(a, 2.0f);
  EXPECT_EQ(follower->count, 1);
  EXPECT_EQ(follower->before, std::vector<float>{1.0f});
  EXPECT_EQ(cs.historyNames().size(), 2u);
  EXPECT_EQ(cs.historyNames().back(), "Set position");
  cs.undo();
  EXPECT_EQ(follower->count, 0);
  EXPECT_FLOAT_EQ(a.transform().position().x(), 1.0f);
  cs.redo();
  EXPECT_EQ(follower->count, 1);
  EXPECT_FLOAT_EQ(a.transform().position().x(), 2.0f);
  EXPECT_EQ(follower->asked, 1) << "not for what is done again";

  // A group is asked about once, as it ends, with all that is in it.
  {
    PhCommandGroupScope group(&cs, 2, "Move");
    place(a, 3.0f);
    place(b, 3.0f);
    EXPECT_EQ(follower->asked, 1);
  }
  EXPECT_EQ(follower->asked, 2);
  EXPECT_EQ(follower->count, 3);
  EXPECT_EQ(cs.historyNames().back(), "Move");
  cs.undo();
  EXPECT_EQ(follower->count, 1);

  // Nothing to add to: the step is as it would be.
  cs.execute(std::make_unique<PhSetPropertyCommand>(&a, "scale",
                                                    vec3(2.0f, 2.0f, 2.0f)));
  EXPECT_EQ(follower->count, 1);
  cs.undo();
  EXPECT_FLOAT_EQ(a.transform().scale().x(), 1.0f);
}

// Edits that are taken together stay so, whether the first was followed or not.
TEST(PhCommandFollowerTest, StepsThatMergeStillDo) {
  PhCommandServer cs;
  const auto follower = std::make_shared<CountingFollower>();
  PhNode3d a;
  const PhCommandDispatchScope scope(std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &run) { run(); }));
  const auto nudge = [&](float x) {
    cs.execute(std::make_unique<PhSetPropertyCommand>(&a, "position",
                                                      vec3(x, 0.0f, 0.0f), 7));
  };
  nudge(1.0f);
  cs.setFollower(follower);
  nudge(2.0f);
  nudge(3.0f);
  EXPECT_EQ(cs.historyNames().size(), 1u);
  EXPECT_EQ(follower->count, 2);
  cs.undo();
  EXPECT_EQ(follower->count, 0);
  EXPECT_FLOAT_EQ(a.transform().position().x(), 0.0f);
  EXPECT_FALSE(cs.canUndo());
  cs.redo();
  EXPECT_EQ(follower->count, 2);
  EXPECT_FLOAT_EQ(a.transform().position().x(), 3.0f);
}

// What a closed scene's thread did goes, and what was added to it.
TEST(PhCommandFollowerTest, AForgottenSceneTakesWhatWasAddedAlong) {
  PhCommandServer cs;
  cs.setFollower(std::make_shared<CountingFollower>());
  PhNode3d a;
  const auto dispatch = std::make_shared<const PhCommandDispatch>(
      [](const std::function<void()> &run) { run(); });
  {
    const PhCommandDispatchScope scope(dispatch);
    cs.execute(std::make_unique<PhSetPropertyCommand>(&a, "position",
                                                      vec3(1.0f, 0.0f, 0.0f)));
  }
  cs.forget(*dispatch);
  EXPECT_FALSE(cs.canUndo());
  EXPECT_TRUE(cs.historyNames().empty());
}

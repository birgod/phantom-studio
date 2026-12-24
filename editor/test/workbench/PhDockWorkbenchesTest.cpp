#include "workbench/PhDockWorkbenches.hpp"

#include "common/PhEditorState.hpp"
#include "workbench/PhDockArrangement.hpp"
#include "workbench/PhWorkbenchStack.hpp"

#include <QApplication>
#include <QLabel>
#include <memory>

#include <QFlexDock/DockManager.h>
#include <QFlexDock/DockPanel.h>
#include <QFlexDock/DockWorkspace.h>
#include <gtest/gtest.h>

using QFlexDock::DockArea;

namespace {

const QString kRoom = QStringLiteral("scene:room");
const QString kHall = QStringLiteral("scene:hall");

// The window without its panels' contents: the outliner on the left, the log
// at the bottom, and the documents, or the Start page, above it.
class PhDockWorkbenchesTest : public ::testing::Test {
protected:
  void SetUp() override { start({}); }
  void TearDown() override { stop(); }

  void start(const std::vector<PhDockWorkbenchConfig> &saved) {
    dock = std::make_unique<QFlexDock::DockManager>();
    dock->setRestoresWindowGeometry(false);
    workspace = dock->createWorkspace("main");
    state = std::make_unique<PhEditorState>();
    stack = std::make_unique<PhWorkbenchStack>(state.get(), new QLabel);
    stack->add({"home", "Home", "home", false, new QLabel});
    benches = std::make_unique<PhDockWorkbenches>(
        dock.get(), workspace, stack.get(), &session,
        PhDockWorkbenches::Panels{
            .tools = [] { return QStringList{"outliner", "log"}; },
            .documents = [this] { return documents; },
            .currentDocument =
                [this] {
                  return documents.isEmpty() ? QString() : documents.front();
                }});
    QObject::connect(benches.get(), &PhDockWorkbenches::savedChanged,
                     benches.get(), [this] { ++saves; });
    benches->load(saved);
    for (const QString &id : {"outliner", "log", "start"})
      dock->registerPanel(id, new QLabel, id);
    dock->movePanel("log", workspace, DockArea::Center);
    dock->movePanel("start", "log", DockArea::Top, -1, 0.75);
    dock->movePanel("outliner", workspace, DockArea::Left, 0.25);
    benches->setDefaultArrangement();
    stack->resize(1200, 800);
    stack->show();
    stack->setProjectOpen(true);
    stack->setCurrent("edit");
  }
  void stop() {
    documents.clear();
    dock.reset();
    benches.reset();
    stack.reset();
    state.reset();
  }

  // As the window opens a scene: worked in, beside the documents there, or in
  // the Start page's place.
  void open(const QString &id) {
    const QString beside = documents.isEmpty() ? "start" : documents.front();
    dock->registerPanel(id, new QLabel, id);
    dock->movePanel(id, beside, DockArea::Center);
    documents.prepend(id);
    dock->closePanel("start");
  }
  void close(const QString &id) {
    documents.removeAll(id);
    if (documents.isEmpty())
      dock->movePanel("start", id, DockArea::Center);
    dock->unregisterPanel(id, QFlexDock::DockManager::PlacementMemory::Forget);
  }
  bool shown(const QString &id) const {
    const auto *panel = dock->panel(id);
    return panel && panel->isOpen();
  }
  bool together(const QString &a, const QString &b) const {
    return dock->tabGroupPanels(a).contains(b);
  }

  PhLayoutConfig session;
  QStringList documents;
  int saves = 0;
  std::unique_ptr<QFlexDock::DockManager> dock;
  QFlexDock::DockWorkspace *workspace = nullptr;
  std::unique_ptr<PhEditorState> state;
  std::unique_ptr<PhWorkbenchStack> stack;
  std::unique_ptr<PhDockWorkbenches> benches;
};

TEST_F(PhDockWorkbenchesTest, EachKeepsItsOwnArrangement) {
  const QString mine = benches->create("Mine");
  EXPECT_EQ(saves, 1);
  ASSERT_TRUE(stack->setCurrent(mine));
  EXPECT_EQ(benches->current(), mine);
  dock->closePanel("outliner");

  ASSERT_TRUE(stack->setCurrent("edit"));
  EXPECT_TRUE(shown("outliner"));
  ASSERT_TRUE(stack->setCurrent(mine));
  EXPECT_FALSE(shown("outliner"));
}

TEST_F(PhDockWorkbenchesTest, HomeLeavesThePanelsAsTheyAre) {
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  dock->closePanel("outliner");
  ASSERT_TRUE(stack->setCurrent("home"));
  EXPECT_EQ(benches->current(), mine);
  EXPECT_FALSE(shown("outliner"));
  ASSERT_TRUE(stack->setCurrent(mine));
  EXPECT_FALSE(shown("outliner"));
}

TEST_F(PhDockWorkbenchesTest, AnOpenDocumentIsInEveryOne) {
  open(kRoom);
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  // Closed and opened while Edit is not in front.
  close(kRoom);
  open(kHall);
  ASSERT_TRUE(shown(kHall));

  ASSERT_TRUE(stack->setCurrent("edit"));
  ASSERT_TRUE(shown(kHall));
  EXPECT_FALSE(together(kHall, "log"));
  EXPECT_FALSE(together(kHall, "outliner"));
  EXPECT_EQ(dock->currentPanel(kHall), kHall);
}

TEST_F(PhDockWorkbenchesTest, ADocumentClosedWhereItIsOpenAgainHasItsTab) {
  open(kRoom);
  open(kHall);
  const QString mine = benches->create("Mine");
  // Edit is left remembering the room as closed.
  dock->closePanel(kRoom);
  ASSERT_TRUE(stack->setCurrent(mine));
  ASSERT_TRUE(shown(kRoom));
  ASSERT_TRUE(stack->setCurrent("edit"));
  EXPECT_TRUE(shown(kRoom));
  EXPECT_TRUE(together(kRoom, kHall));
}

TEST_F(PhDockWorkbenchesTest, TheDocumentWorkedInStaysInFront) {
  open(kRoom);
  open(kHall);
  const QString mine = benches->create("Mine"); // the hall in front
  ASSERT_TRUE(stack->setCurrent(mine));
  dock->raisePanel(kRoom);
  documents = {kRoom, kHall};

  QStringList fronts;
  QObject::connect(dock.get(), &QFlexDock::DockManager::layoutChanged,
                   benches.get(), [&] { fronts << dock->currentPanel(kRoom); });
  ASSERT_TRUE(stack->setCurrent("edit"));
  ASSERT_FALSE(fronts.isEmpty());
  // Not even for a moment: the outliner and the properties follow it.
  for (const QString &front : fronts)
    EXPECT_EQ(front, kRoom);
}

TEST_F(PhDockWorkbenchesTest, ResetReturnsToTheSavedArrangement) {
  open(kRoom);
  dock->closePanel("outliner");
  benches->keepAsStart("edit");
  ASSERT_EQ(benches->saved().size(), 1u);
  EXPECT_EQ(benches->saved()[0].layout.find("scene:"), std::string::npos);

  dock->openPanel("outliner");
  dock->closePanel("log");
  benches->reset("edit");
  EXPECT_FALSE(shown("outliner"));
  EXPECT_TRUE(shown("log"));
  EXPECT_TRUE(shown(kRoom));

  benches->resetToDefault("edit");
  EXPECT_TRUE(shown("outliner"));
  EXPECT_TRUE(shown(kRoom));
  EXPECT_FALSE(together(kRoom, "log"));
  EXPECT_FALSE(benches->isOwn("edit"));
}

TEST_F(PhDockWorkbenchesTest, OneNotInFrontIsResetForWhenItIs) {
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  dock->closePanel("outliner");
  ASSERT_TRUE(stack->setCurrent("edit"));
  benches->reset(mine);
  EXPECT_TRUE(shown("outliner"));
  ASSERT_TRUE(stack->setCurrent(mine));
  EXPECT_TRUE(shown("outliner"));
}

TEST_F(PhDockWorkbenchesTest, OneRemovedLeavesThePanelsToTheNext) {
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  dock->closePanel("outliner");
  // Under Home.
  ASSERT_TRUE(stack->setCurrent("home"));
  benches->remove(mine);
  EXPECT_EQ(benches->current(), "edit");
  EXPECT_TRUE(shown("outliner"));
  EXPECT_EQ(stack->current(), "home");
  EXPECT_TRUE(benches->saved().empty());

  const QString other = benches->create("Other");
  ASSERT_TRUE(stack->setCurrent(other));
  benches->remove(other);
  EXPECT_EQ(stack->current(), "edit");
  EXPECT_EQ(benches->current(), "edit");
  ASSERT_EQ(session.arrangements.size(), 1u);
  EXPECT_EQ(session.arrangements[0].workbench, "edit");

  benches->remove("edit");
  EXPECT_TRUE(stack->setCurrent("edit"));
}

TEST_F(PhDockWorkbenchesTest, OneRemovedWithoutAProjectBringsNoPanelsOut) {
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  stack->setProjectOpen(false);
  dock->closePanels({"outliner", "log", "start"});
  benches->remove(mine);
  EXPECT_EQ(benches->current(), "edit");
  EXPECT_FALSE(shown("outliner"));
  EXPECT_FALSE(shown("log"));
}

TEST_F(PhDockWorkbenchesTest, ACopyIsRenamedApart) {
  const QString mine = benches->create("Mine");
  EXPECT_EQ(benches->freeTitle("Mine"), "Mine 2");
  EXPECT_EQ(benches->freeTitle("Edit"), "Edit 2");
  const QString copy = benches->duplicate(mine, "Copy");
  benches->rename(copy, "Yours");
  EXPECT_EQ(benches->title(copy), "Yours");
  EXPECT_EQ(benches->title(mine), "Mine");
  EXPECT_EQ(state->workbenches().size(), 4);
}

TEST_F(PhDockWorkbenchesTest, AnotherProjectHasThemAsTheyStart) {
  open(kRoom);
  dock->closePanel("outliner");
  const QString mine = benches->create("Mine");
  const auto saved = benches->saved();
  stop();

  session = {};
  start(saved);
  benches->openSession({});
  EXPECT_EQ(benches->current(), "edit");
  EXPECT_TRUE(shown("outliner"));
  ASSERT_TRUE(stack->setCurrent(mine));
  EXPECT_FALSE(shown("outliner"));
  EXPECT_TRUE(shown("start")) << "where the document was";
  EXPECT_FALSE(together("start", "log"));
}

TEST_F(PhDockWorkbenchesTest, TheSessionOpensTheOneLastWorkedIn) {
  const QString mine = benches->create("Mine");
  ASSERT_TRUE(stack->setCurrent(mine));
  dock->closePanel("outliner");
  benches->keep();
  const auto saved = benches->saved();
  stop();

  session.arrangements.push_back({"dock:gone", "{}"});
  start(saved);
  benches->openSession({});
  EXPECT_EQ(benches->current(), mine);
  EXPECT_FALSE(shown("outliner"));
  EXPECT_EQ(session.arrangements.size(), 2u);
  // The project's own choice goes first; one that is not there does not count.
  benches->openSession("edit");
  EXPECT_EQ(benches->current(), "edit");
  EXPECT_TRUE(shown("outliner"));
  benches->openSession("PhantomFoo.bar");
  EXPECT_EQ(benches->current(), "edit");
}

TEST_F(PhDockWorkbenchesTest, LayoutsSavedByNameBecomeWorkbenches) {
  open(kRoom);
  dock->closePanel("outliner");
  const std::string layout = dock->saveLayout().toStdString();
  dock->openPanel("outliner");
  session.templates = {{"Wide", layout}, {"Edit", layout}, {"Empty", ""}};
  benches->openSession({});
  EXPECT_TRUE(session.templates.empty());
  ASSERT_EQ(benches->saved().size(), 2u);
  EXPECT_EQ(benches->saved()[0].title, "Wide");
  EXPECT_EQ(benches->saved()[1].title, "Edit 2");
  EXPECT_EQ(saves, 1);
  ASSERT_TRUE(
      stack->setCurrent(QString::fromStdString(benches->saved()[0].id)));
  EXPECT_FALSE(shown("outliner"));
  EXPECT_TRUE(shown(kRoom));

  // The same layout saved in another project.
  session.templates = {{"Wide", layout}};
  benches->openSession({});
  EXPECT_EQ(benches->saved().size(), 2u);
}

TEST_F(PhDockWorkbenchesTest, OneThatCannotBeReadStartsAnew) {
  session.arrangements = {{"edit", "not a layout"}};
  dock->closePanel("outliner");
  benches->openSession({});
  EXPECT_TRUE(shown("outliner"));
}

TEST(PhDockArrangement, WithoutAPlaceForDocumentsTheyAreLeftOut) {
  const QByteArray tools =
      R"({"windows":[{"id":"main","kind":"workspace","layout":)"
      R"({"type":"tabs","panels":["log"],"active":"log","weight":1}}],)"
      R"("panelMemory":{"scene:a":{},"outliner":{}}})";
  const QByteArray result =
      PhDockArrangement::withDocuments(tools, {"scene:a"}, "scene:a");
  EXPECT_FALSE(result.contains("scene:a")) << "nor remembered as closed";
  EXPECT_TRUE(result.contains("outliner"));
  EXPECT_EQ(PhDockArrangement::withDocuments("nonsense", {}), "nonsense");
}

TEST(PhDockArrangement, AToolPanelInFrontOfTheDocumentsStaysThere) {
  const QByteArray shared =
      R"({"windows":[{"id":"main","kind":"workspace","layout":)"
      R"({"type":"tabs","panels":["scene:a","log"],"active":"log",)"
      R"("weight":1},"maximizedPanel":"log"}]})";
  const QByteArray result =
      PhDockArrangement::withDocuments(shared, {"scene:b"}, "scene:b");
  EXPECT_TRUE(result.contains(R"("active":"log")"));
  EXPECT_TRUE(result.contains(R"("maximizedPanel":"log")"));
  EXPECT_TRUE(result.contains("scene:b"));
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

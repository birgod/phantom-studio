#include "workbench/PhWorkbenchStack.hpp"

#include "common/PhEditorState.hpp"

#include <QApplication>
#include <QLabel>

#include <gtest/gtest.h>

namespace {

QStringList ids(const PhEditorState &state) {
  QStringList list;
  for (const QVariant &entry : state.workbenches())
    list << entry.toMap().value("id").toString();
  return list;
}

bool enabled(const PhEditorState &state, const QString &id) {
  for (const QVariant &entry : state.workbenches())
    if (entry.toMap().value("id") == id)
      return entry.toMap().value("enabled").toBool();
  return false;
}

struct Stack {
  PhEditorState state;
  PhWorkbenchStack stack{&state, new QLabel};
  Stack() {
    stack.add({"home", "Home", "home", false, new QLabel});
    stack.add({"edit", "Edit", "edit", true, new QLabel});
  }
};

TEST(PhWorkbenchStack, WithoutAProjectOnlyHomeCanBeChosen) {
  Stack s;
  EXPECT_EQ(ids(s.state), (QStringList{"home", "edit"}));
  EXPECT_EQ(s.stack.current(), "home");
  EXPECT_FALSE(enabled(s.state, "edit"));
  EXPECT_FALSE(s.stack.setCurrent("edit"));
  // Asked from QML, as the bar does.
  s.state.requestWorkbench("edit");
  EXPECT_EQ(s.state.currentWorkbench(), "home");
}

TEST(PhWorkbenchStack, ClosingTheProjectLeavesForHome) {
  Stack s;
  s.stack.setProjectOpen(true);
  EXPECT_TRUE(enabled(s.state, "edit"));
  s.state.requestWorkbench("edit");
  EXPECT_EQ(s.stack.current(), "edit");
  EXPECT_EQ(s.state.currentWorkbench(), "edit");

  s.stack.setProjectOpen(false);
  EXPECT_EQ(s.stack.current(), "home");
  EXPECT_FALSE(enabled(s.state, "edit"));
}

TEST(PhWorkbenchStack, HomeStaysChosenWhileAProjectIsOpen) {
  Stack s;
  s.stack.setProjectOpen(true);
  EXPECT_EQ(s.stack.current(), "home");
  EXPECT_TRUE(s.stack.setCurrent("edit"));
  EXPECT_TRUE(s.stack.setCurrent("home"));
  s.stack.setProjectOpen(true);
  EXPECT_EQ(s.stack.current(), "home");
  EXPECT_FALSE(s.stack.setCurrent("no-such"));
  EXPECT_EQ(s.stack.current(), "home");
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

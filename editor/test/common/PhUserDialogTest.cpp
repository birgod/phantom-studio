#include "PhEditor.hpp"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <functional>

#include <gtest/gtest.h>

// A dialog around a form that asks to be of a size.
namespace {

struct Shown {
  QSize form, view, dialog, screen;
  // Where the form ends, and where the buttons begin.
  int formEnd = 0, buttons = 0;
};

class PhUserDialogTest : public ::testing::Test {
protected:
  // Opens it, has `change` done to it, and takes it as it is then.
  Shown open(int width, int height,
             const std::function<void(QDialog &)> &change = {}) {
    const QString path = dir.filePath("Form.qml");
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QStringLiteral("import QtQuick\n"
                              "Item { implicitWidth: %1; implicitHeight: %2\n"
                              "  property var result: ({ taken: true }) }")
                   .arg(width)
                   .arg(height)
                   .toUtf8());
    file.close();
    Shown shown;
    QTimer::singleShot(0, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      if (change)
        change(*dialog);
      QApplication::processEvents();
      const auto *view = dialog->findChild<QQuickWidget *>();
      shown = {view->rootObject()->size().toSize(),
               view->size(),
               dialog->size(),
               dialog->screen()->availableSize(),
               view->geometry().top() +
                   static_cast<int>(view->rootObject()->height()),
               dialog->findChild<QDialogButtonBox *>()->geometry().top()};
      dialog->accept();
    });
    QVariantMap result;
    QMetaObject::invokeMethod(
        &PhEditor::instance(), "openDialog", Q_RETURN_ARG(QVariantMap, result),
        Q_ARG(QString, QUrl::fromLocalFile(path).toString()),
        Q_ARG(QString, "Form"), Q_ARG(QVariantMap, {}));
    EXPECT_TRUE(result["taken"].toBool());
    return shown;
  }

  QTemporaryDir dir;
};

} // namespace

TEST_F(PhUserDialogTest, AFormThatThereIsRoomForIsAsLargeAsItAsks) {
  // More than the two thirds Qt would leave it.
  const int height = QGuiApplication::primaryScreen()->size().height() * 3 / 4;
  const Shown shown = open(300, height);
  EXPECT_EQ(shown.form, QSize(300, height));
  EXPECT_EQ(shown.view, shown.form);
  EXPECT_LE(shown.formEnd, shown.buttons);
}

TEST_F(PhUserDialogTest, ALargerOneIsAllOnTheScreen) {
  const Shown shown = open(300, 5000);
  EXPECT_LT(shown.dialog.height(), shown.screen.height());
  EXPECT_GT(shown.dialog.height(), shown.screen.height() / 2);
  EXPECT_EQ(shown.form, shown.view) << "nothing of it is cut off";
  EXPECT_LE(shown.formEnd, shown.buttons);
}

TEST_F(PhUserDialogTest, TheFormGrowsWithTheDialog) {
  const Shown shown = open(200, 100, [](QDialog &dialog) {
    dialog.resize(dialog.size() + QSize(50, 60));
  });
  EXPECT_EQ(shown.form, QSize(250, 160));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
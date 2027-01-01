// The About window's page: what it makes, and the licences it shows.

#include "common/PhIconProvider.hpp"
#include "theme/PhTheme.hpp"

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>

#include <gtest/gtest.h>

namespace {

constexpr int kLicenses = 90;

// As PhAboutModel, with licences of its own: of three components, each with a
// text longer than the room for it.
class About : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString name MEMBER _name CONSTANT)
  Q_PROPERTY(QString buildStamp MEMBER _name CONSTANT)
  Q_PROPERTY(QString copyright MEMBER _name CONSTANT)
  Q_PROPERTY(QVariantList licenses READ licenses CONSTANT)
public:
  QVariantList licenses() const {
    QVariantList list;
    for (int i = 0; i < kLicenses; ++i)
      list << QVariantMap{{"component", QString("Part %1").arg(i / 30)},
                          {"name", QString("Library %1").arg(i)},
                          {"spdx", "MIT"},
                          {"hasText", true}};
    return list;
  }
  Q_INVOKABLE QString licenseText(int index) const {
    return QString("Licence %1\n").arg(index).repeated(100);
  }

private:
  QString _name = "Phantom";
};

class PhAboutDialogTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load("dark"));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    PhIconProvider::install(&engine);
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &all) {
                       for (const QQmlError &one : all)
                         warnings << one.toString();
                     });
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("about", &about);
    QQmlComponent component(&engine, QUrl("qrc:/src/window/AboutDialog.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    page.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(page, nullptr) << component.errorString().toStdString();
    page->setParentItem(window.contentItem());
    page->setSize({520, 420});
    window.resize(520, 420);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    settle();
  }
  void TearDown() override {
    page.reset();
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join('\n').toStdString();
  }

  void settle() {
    for (int i = 0; i < 4; ++i) {
      QCoreApplication::processEvents();
      window.grabWindow(); // lays the page out
    }
  }
  static QQuickItem *under(QQuickItem *item, const QString &name) {
    if (item->objectName() == name)
      return item;
    for (QQuickItem *child : item->childItems())
      if (QQuickItem *found = under(child, name))
        return found;
    return nullptr;
  }
  QQuickItem *box(const QString &name) const { return under(page.get(), name); }
  // How many of the licences have a row.
  int made() const {
    int rows = 0;
    for (int i = 0; i < kLicenses; ++i)
      rows += box(QString("show%1").arg(i)) != nullptr;
    return rows;
  }
  void showLicenses() {
    page->setProperty("showingLicenses", true);
    settle();
  }
  void scrollTo(const char *where) {
    QMetaObject::invokeMethod(box("licenses"), where);
    settle();
  }

  PhTheme theme;
  About about;
  QStringList warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> page;
};

} // namespace

TEST_F(PhAboutDialogTest, LicencesAreMadeOnlyWhereTheyAreSeen) {
  EXPECT_EQ(made(), 0) << "the card shows none";
  showLicenses();
  EXPECT_NE(box("show0"), nullptr);
  EXPECT_LT(made(), kLicenses / 2);
  scrollTo("positionViewAtEnd");
  EXPECT_NE(box(QString("show%1").arg(kLicenses - 1)), nullptr);
  EXPECT_LT(made(), kLicenses / 2);
}

TEST_F(PhAboutDialogTest, ATextStaysOpenWhileItsRowIsOutOfSight) {
  showLicenses();
  EXPECT_EQ(box("text1"), nullptr);
  QMetaObject::invokeMethod(box("show1"), "clicked");
  settle();
  ASSERT_NE(box("text1"), nullptr);
  // All of it can be scrolled to.
  EXPECT_GT(box("text1")->property("contentHeight").toReal(),
            box("text1")->height());

  scrollTo("positionViewAtEnd");
  EXPECT_EQ(box("text1"), nullptr);
  scrollTo("positionViewAtBeginning");
  EXPECT_NE(box("text1"), nullptr);
  EXPECT_EQ(box("text0"), nullptr);

  QMetaObject::invokeMethod(box("show1"), "clicked");
  settle();
  EXPECT_EQ(box("text1"), nullptr);
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhAboutDialogTest.moc"

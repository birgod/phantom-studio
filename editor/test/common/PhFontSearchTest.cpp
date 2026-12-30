#include "PhEditor.hpp"
#include "common/PhFontChoices.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/font/PhSystemFontResource.hpp>
#include <PhProject.hpp>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// A font of this computer chosen for the project, in the form a field that
// takes one opens.
namespace {
namespace fs = std::filesystem;

class PhFontSearchTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
    PhEditor::attachEngine(&PhEngine::instance());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    dir =
        fs::temp_directory_path() /
        ("ph-font-search-" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    ASSERT_TRUE(PhProject::create(dir.string(), "Fonts"));
    ASSERT_TRUE(PhEngine::instance().openProject(dir.string()));
    if (PhFontSystem::listFonts().empty())
      GTEST_SKIP() << "no fonts on this computer";
    ASSERT_TRUE(theme.load("dark"));
    QObject::connect(&engine, &QQmlEngine::warnings,
                     [this](const QList<QQmlError> &errors) {
                       for (const auto &error : errors)
                         warnings << error.toString();
                     });
  }
  void TearDown() override {
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join("\n").toStdString();
    form.reset();
    PhEngine::instance().closeProject();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }

  void open(const QVariantList &candidates, const QString &currentId) {
    auto *context = engine.rootContext();
    context->setContextProperty("editor", &PhEditor::instance());
    context->setContextProperty("theme", &theme);
    context->setContextProperty("Theme", &theme); // the style's
    context->setContextProperty("candidates", candidates);
    context->setContextProperty("currentId", currentId);
    QQmlComponent component(&engine,
                            QUrl("qrc:/src/common/dialogs/FontSearchForm.qml"));
    form.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(form, nullptr) << component.errorString().toStdString();
    form->setParentItem(window.contentItem());
    form->setSize({460.0, 520.0});
    QCoreApplication::processEvents();
  }
  void search(const QString &text) {
    form->findChild<QObject *>("search")->setProperty("text", text);
    QCoreApplication::processEvents();
  }
  QVariantMap result() const { return form->property("result").toMap(); }
  QString shownStyle() const {
    return form->findChild<QObject *>("style")
        ->property("currentText")
        .toString();
  }
  static QVariantMap familyWithStyles() {
    for (const QVariant &each : PhFontChoices::families())
      if (const QVariantMap font = each.toMap();
          font["styles"].toStringList().size() > 1 &&
          font["styles"].toStringList().first() != font["style"].toString())
        return font;
    return {};
  }

  fs::path dir;
  PhTheme theme;
  QStringList warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> form;
};

} // namespace

TEST_F(PhFontSearchTest, EveryFamilyIsThereOnceWithAStyleItHas) {
  QStringList names;
  for (const QVariant &each : PhFontChoices::families()) {
    const QVariantMap font = each.toMap();
    const QString family = font["family"].toString();
    EXPECT_FALSE(names.contains(family)) << family.toStdString();
    names << family;
    EXPECT_TRUE(
        font["styles"].toStringList().contains(font["style"].toString()))
        << family.toStdString();
    if (font["styles"].toStringList().contains("Regular"))
      EXPECT_EQ(font["style"].toString(), "Regular") << family.toStdString();
  }
  EXPECT_EQ(static_cast<size_t>(names.size()),
            PhFontSystem::listFamilies().size());
}

TEST_F(PhFontSearchTest, OneThatIsChosenIsAnAssetOfTheProject) {
  const PhFontFaceInfo &font = PhFontSystem::listFonts().front();
  const QString family = QString::fromStdString(font.family);
  const QString style = QString::fromStdString(font.style);
  const QString id = PhFontChoices::assetOf(family, style);
  ASSERT_FALSE(id.isEmpty());
  EXPECT_EQ(PhFontChoices::assetOf(family, style), id) << "made once";
  const QVariantMap named = PhFontChoices::of(id);
  EXPECT_EQ(named["family"].toString(), family);
  EXPECT_EQ(named["style"].toString(), style);
  EXPECT_TRUE(PhFontChoices::of("").isEmpty());
  EXPECT_TRUE(PhFontChoices::of("no-such-asset").isEmpty());
}

TEST_F(PhFontSearchTest, AFamilyIsSoughtByItsNameAndGivenAStyle) {
  const QVariantMap font = familyWithStyles();
  if (font.isEmpty())
    GTEST_SKIP() << "no family with a lighter style on this computer";
  open({}, "");
  EXPECT_EQ(result(), (QVariantMap{{"id", ""}})) << "none";

  search(" " + font["family"].toString().toUpper());
  const QVariantMap first = result();
  EXPECT_TRUE(first["family"].toString().contains(font["family"].toString(),
                                                  Qt::CaseInsensitive));
  EXPECT_EQ(shownStyle(), first["style"].toString())
      << "what is shown is what is taken";

  auto *styles = form->findChild<QObject *>("style");
  const int last = styles->property("count").toInt() - 1;
  QMetaObject::invokeMethod(styles, "activated", Q_ARG(int, last));
  EXPECT_EQ(result()["style"].toString(), shownStyle());

  search("no font is called this");
  EXPECT_TRUE(result().isEmpty());
}

TEST_F(PhFontSearchTest, AFontIsSoughtByItsNameInTheUsersLanguage) {
  QVariantMap font;
  for (const QVariant &each : PhFontChoices::families())
    if (!each.toMap()["local"].toString().isEmpty())
      font = each.toMap();
  if (font.isEmpty())
    GTEST_SKIP() << "no font with such a name on this computer";
  open({}, "");
  // Full-width letters are the same as others.
  search(font["local"].toString().normalized(QString::NormalizationForm_KC));
  EXPECT_FALSE(result()["family"].toString().isEmpty());
}

TEST_F(PhFontSearchTest, TheOneThatIsThereIsChosenAndTakesAnotherStyle) {
  const QVariantMap font = familyWithStyles();
  if (font.isEmpty())
    GTEST_SKIP() << "no family with a lighter style on this computer";
  const QString family = font["family"].toString();
  const QString id = PhFontChoices::assetOf(family, font["style"].toString());
  ASSERT_FALSE(id.isEmpty());
  open({QVariantMap{{"id", "other"}, {"name", "Another"}},
        QVariantMap{{"id", id}, {"name", "Mine"}}},
       id);
  EXPECT_EQ(result(), (QVariantMap{{"id", id}}));
  EXPECT_EQ(shownStyle(), font["style"].toString());

  auto *styles = form->findChild<QObject *>("style");
  QMetaObject::invokeMethod(styles, "activated", Q_ARG(int, 0));
  EXPECT_EQ(result(),
            (QVariantMap{{"family", family},
                         {"style", font["styles"].toStringList().first()}}));

  // One the project has as a file is taken as it is.
  search("another");
  EXPECT_EQ(result(), (QVariantMap{{"id", "other"}}));
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

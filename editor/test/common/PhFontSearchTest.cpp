#include "PhEditor.hpp"
#include "common/PhFontChoices.hpp"
#include "common/PhIconProvider.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhFontAssets.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <font/PhFontSystem.hpp>
#include <resource/font/PhFontSetResource.hpp>
#include <resource/font/PhSystemFontResource.hpp>
#include <PhProject.hpp>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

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
    if (!PhFontSystem::findFor(U'g'))
      GTEST_SKIP() << "no font with Latin letters on this computer";
    ASSERT_TRUE(theme.load("dark"));
    engine.addImageProvider("phicon", new PhIconProvider);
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
  static PhAssetServer &assets() {
    return PhEngine::instance().getSubsystem<PhAssetServer>();
  }
  // The project's: "Pair", of a font with the letters a sample is written in
  // and `fallback`. ⚠️ Not just any font: the first by name can be one of
  // Arabic alone, of which no sample is made.
  static std::shared_ptr<PhFontSetResource>
  fontSet(const PhFontFaceInfo &fallback) {
    PhFontSet set;
    for (auto [to, info] : {std::pair(&set.font, *PhFontSystem::findFor(U'g')),
                            std::pair(&set.fallbackFont, fallback)}) {
      auto font = std::make_shared<PhSystemFontResource>();
      font->setFamily(info.family);
      font->setStyle(info.style);
      *to = std::shared_ptr<PhFontResource>(font);
    }
    const std::string path = "assets://Pair.asset";
    EXPECT_TRUE(assets().createAsset("FontSetResource", path));
    return phKeepFontSet(assets(), path, set);
  }
  // What shows the picture that is called that, in the chosen row or in all of
  // it; null where there is none.
  const QQuickItem *pictureItem(const QString &name) const {
    const std::function<const QQuickItem *(const QQuickItem *)> look =
        [&](const QQuickItem *item) -> const QQuickItem * {
      if (item->objectName() == name)
        return item->property("source").toUrl().isEmpty() ? nullptr : item;
      for (const QQuickItem *child : item->childItems())
        if (const auto *found = look(child))
          return found;
      return nullptr;
    };
    if (const auto *list = form->findChild<QObject *>("fonts"))
      if (name == "sample")
        return look(list->property("currentItem").value<QQuickItem *>());
    return look(form.get());
  }
  QUrl picture(const QString &name) const {
    const auto *item = pictureItem(name);
    return item ? item->property("source").toUrl() : QUrl();
  }
  // Each pixel of the picture is one of the screen, not a mix of two.
  void expectSharp(const QString &name) const {
    const auto *item = pictureItem(name);
    ASSERT_NE(item, nullptr);
    const double ratio = window.devicePixelRatio();
    const QPointF at = item->mapToScene({0, 0}) * ratio;
    EXPECT_NEAR(at.x(), std::round(at.x()), 1e-3) << name.toStdString();
    EXPECT_NEAR(at.y(), std::round(at.y()), 1e-3) << name.toStdString();
    EXPECT_NEAR(item->width() * ratio, item->implicitWidth(), 1e-3);
    EXPECT_NEAR(item->height() * ratio, item->implicitHeight(), 1e-3);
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
  const PhFontFaceInfo font = PhFontSystem::listFonts().front();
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

TEST_F(PhFontSearchTest, AFontSetIsShownInItsLetters) {
  const auto set = fontSet(PhFontSystem::listFonts().back());
  ASSERT_TRUE(set);
  const QString id = QString::fromStdString(set->id());
  const QVariantMap installed = PhFontChoices::families().front().toMap();
  open({QVariantMap{{"id", "other"}, {"name", "Pair of none"}},
        QVariantMap{{"id", id}, {"name", "Pair"}}},
       id);
  ASSERT_EQ(result(), (QVariantMap{{"id", id}}));
  EXPECT_GT(form->findChild<QQuickItem *>("fonts")->height(), 380.0)
      << "nearly all of the form is the list";
  const QUrl shown = picture("shown");
  EXPECT_TRUE(shown.toString().startsWith("data:image/png;base64,"));
  EXPECT_TRUE(
      picture("sample").toString().startsWith("data:image/png;base64,"));
  EXPECT_NE(picture("sample"), shown) << "smaller";
  QImage image;
  ASSERT_TRUE(image.loadFromData(
      QByteArray::fromBase64(shown.toString().section(',', 1).toLatin1())));
  EXPECT_GE(image.height(), 20);
  EXPECT_GT(image.width(), image.height());

  // One of this computer is in the font itself.
  search(installed["family"].toString());
  EXPECT_TRUE(picture("sample").isEmpty());
  EXPECT_TRUE(picture("shown").isEmpty());
  // And there is nothing to show of what is no font.
  search("pair of none");
  EXPECT_EQ(result(), (QVariantMap{{"id", "other"}}));
  EXPECT_TRUE(picture("sample").isEmpty());
  EXPECT_TRUE(picture("shown").isEmpty());
}

TEST_F(PhFontSearchTest, ASampleIsSharpWhereTheScreenIsEnlarged) {
  ASSERT_DOUBLE_EQ(window.devicePixelRatio(), 1.25);
  const auto set = fontSet(PhFontSystem::listFonts().back());
  ASSERT_TRUE(set);
  const QString id = QString::fromStdString(set->id());
  open({QVariantMap{{"id", id}, {"name", "Pair"}}}, id);
  expectSharp("sample");
  expectSharp("shown");
  // Wherever the list is scrolled to, and the form is.
  auto *list = form->findChild<QObject *>("fonts");
  for (const double y : {1.0, 2.5, 7.3}) {
    list->setProperty("contentY", y);
    form->setPosition({y, y / 3});
    expectSharp("sample");
    expectSharp("shown");
  }
}

TEST_F(PhFontSearchTest, ASampleHasOnlyLettersOfTheFont) {
  const QString id = PhFontChoices::assetOf("Arial", "Regular");
  if (id.isEmpty() || PhFontSystem::faceFor("Arial")->family != "Arial")
    GTEST_SKIP() << "no such font on this computer";
  const auto sample = [&](const QString &letters) {
    return PhFontChoices::sampleOf(id, letters, 20, Qt::white);
  };
  EXPECT_FALSE(sample("AaBb 123").isEmpty());
  EXPECT_EQ(sample("あア亜 AaBb 123"), sample("AaBb 123"));
  EXPECT_TRUE(sample("あア亜 ").isEmpty());
}

TEST_F(PhFontSearchTest, AFieldShowsAThumbnailOnceThereIsOne) {
  const auto set = fontSet(PhFontSystem::listFonts().back());
  ASSERT_TRUE(set);
  auto *context = engine.rootContext();
  context->setContextProperty("editor", &PhEditor::instance());
  context->setContextProperty("theme", &theme);
  context->setContextProperty("Theme", &theme);
  QQmlComponent component(&engine);
  component.loadFromModule("PhantomEditor", "PhObjectField");
  form.reset(qobject_cast<QQuickItem *>(component.createWithInitialProperties(
      {{"valueName", "Pair"},
       {"currentId", QString::fromStdString(set->id())}})));
  ASSERT_NE(form, nullptr) << component.errorString().toStdString();
  form->setParentItem(window.contentItem());
  const auto shown = [&] { return picture("thumbnail"); };
  const auto wait = [&](const QUrl &was) {
    for (QDeadlineTimer time(5000); shown() == was && !time.hasExpired();) {
      PhEngine::instance().getSubsystem<PhPreviewServer>().update();
      QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
  };
  EXPECT_TRUE(shown().isEmpty()) << "none is made yet";
  wait({});
  const QUrl first = shown();
  ASSERT_TRUE(first.isLocalFile());
  EXPECT_EQ(QImage(first.toLocalFile()).width(), 32);

  // Saved again, it has the new one and until then the old.
  QThread::msleep(20); // files tell their age in no finer steps
  set->setFallbackSize(0.5f);
  ASSERT_TRUE(assets().saveInstanceAsset(assets().pathForId(set->id())));
  emit PhEditor::instance().assetSaved(QString::fromStdString(set -> id()));
  EXPECT_EQ(shown(), first);
  wait(first);
  EXPECT_NE(shown(), first);
  EXPECT_TRUE(shown().isLocalFile());

  form->setProperty("valueName", "None");
  form->setProperty("currentId", "");
  EXPECT_TRUE(shown().isEmpty());
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_SCALE_FACTOR", "1.25");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

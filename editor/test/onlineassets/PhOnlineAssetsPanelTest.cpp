// What a site offers as the panel shows it, and one of it put into a project.

#include "PhEditor.hpp"
#include "common/PhIconProvider.hpp"
#include "onlineassets/PhOnlineAssetsModel.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhFilePath.hpp>
#include <PhProject.hpp>

#include <QApplication>
#include <QBuffer>
#include <QFont>
#include <QImage>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QWidget>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class Editor : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool projectOpen MEMBER projectOpen NOTIFY changed)
public:
  Q_INVOKABLE void requestSettings(const QString &section) { asked = section; }

  bool projectOpen = true;
  QString asked; // the settings section
signals:
  void changed();
};

// Takes the choice it is told to, where a menu would be.
class Menu : public QObject {
  Q_OBJECT
public:
  Q_INVOKABLE void showChoiceMenu(const QStringList &options, int current,
                                  const QJSValue &done, QQuickItem *) {
    offered = options;
    was = current;
    if (const auto index = options.indexOf(choice); index >= 0)
      done.call({static_cast<int>(index)});
  }

  QString choice;
  QStringList offered;
  int was = -1;
};

// A hundred environments, each a red picture.
class Site : public PhAssetSource {
public:
  explicit Site(std::string picture) : _picture(std::move(picture)) {}

  std::string name() const override { return "Site"; }
  std::string website() const override { return "https://example.com"; }
  std::string credit() const override { return "Powered by Site"; }
  std::vector<PhOnlineAssetKind> kinds() const override {
    return {PhOnlineAssetKind::Model, PhOnlineAssetKind::Environment};
  }
  PhRestrictedLicense restrictedLicense() const override {
    if (isNonCommercial)
      return {.name = "Creative Commons NonCommercial",
              .version = version,
              .url = "https://example.com/nc",
              .terms = "Use it as you like, but not in work that is mainly "
                       "for commercial advantage or payment.",
              .isNonCommercial = true};
    return isSelling
               ? PhRestrictedLicense{"Site Royalty Free", version,
                                     "https://example.com/terms",
                                     "Use it as you like.\nNobody may be able "
                                     "to take it out of your work again. You "
                                     "answer for it when somebody does take "
                                     "it out, also when you did not know of "
                                     "that. This one is between you and who "
                                     "made it, from when you download it.",
                                     true}
               : PhRestrictedLicense{};
  }
  std::vector<PhOnlineAssetLicense> licenses() const override {
    if (!isFiltering)
      return {};
    return {
        {"CC0-1.0", "CC0"}, {"CC-BY-4.0", "CC BY"}, {"NC", "CC BY-NC", true}};
  }
  std::vector<PhOnlineAssetSort> sorts() const override {
    if (!isFiltering)
      return {};
    return {PhOnlineAssetSort::Relevance, PhOnlineAssetSort::Popular,
            PhOnlineAssetSort::Newest, PhOnlineAssetSort::Name};
  }
  bool hasRealSizes() const override { return !isFiltering; }
  std::string settingsSection() const override {
    return isFiltering ? "SiteSettings" : "";
  }
  bool categories(std::optional<PhOnlineAssetKind> kind, std::stop_token,
                  std::vector<PhOnlineAssetCategory> &categories,
                  std::string &) override {
    ++categoryRequests;
    if (isFiltering && kind != PhOnlineAssetKind::Environment)
      categories = {{"chairs", "Chairs"}, {"tables", "Tables"}};
    return true;
  }
  PhOnlineAssetQuery last() {
    std::lock_guard lock(_mutex);
    return _last;
  }
  bool search(const PhOnlineAssetQuery &query, std::stop_token,
              PhOnlineAssetPage &page, std::string &error) override {
    {
      std::lock_guard lock(_mutex);
      _last = query;
    }
    ++searches;
    if (fails) {
      error = "cannot reach the site";
      return false;
    }
    const int count = query.words == "nothing"                 ? 0
                      : query.kind == PhOnlineAssetKind::Model ? 3
                                                               : 100;
    page.total = static_cast<size_t>(count);
    for (int i = static_cast<int>(query.offset);
         i < count && page.assets.size() < query.limit; ++i) {
      if (passesOver > 0) {
        page.next = std::min(query.offset + query.limit, page.total);
        if (static_cast<size_t>(i) >= page.next)
          break;
        if (i % passesOver == 0)
          continue;
      }
      PhOnlineAsset asset;
      asset.id = "sky" + std::to_string(i);
      asset.name = "Sky " + std::to_string(i);
      asset.kind = isFiltering ? PhOnlineAssetKind::Model
                               : PhOnlineAssetKind::Environment;
      asset.picture = _picture;
      asset.origin = {"Site",
                      asset.id,
                      "",
                      "https://example.com/sky",
                      {"Ann", "Ben"},
                      "CC0-1.0",
                      "https://example.com/cc0"};
      if (query.withRestricted && i % 2 == 1) {
        asset.origin.license = restrictedLicense().name;
        asset.origin.isProtected = isSelling;
        asset.origin.isNonCommercial = isNonCommercial;
      }
      page.assets.push_back(std::move(asset));
    }
    if (hidesTotal) {
      const size_t next = query.offset + query.limit;
      page.next = next < page.total ? next : 0;
      page.total = 0;
    }
    return true;
  }
  bool variants(const PhOnlineAsset &asset, std::stop_token,
                std::vector<PhOnlineAssetVariant> &variants,
                std::string &) override {
    for (const char *size : {"1k", "2k", "4k"}) {
      const std::string file = asset.id + "_" + size + ".png";
      variants.push_back({size, {{file, _picture, 0, ""}}, file, {}});
    }
    return true;
  }

  std::string version = "2026-01-01"; // of its licence
  std::atomic<bool> isSelling{false};
  std::atomic<bool> isNonCommercial{false};
  // Its models are of any size, and there is more to choose by.
  std::atomic<bool> isFiltering{false};
  std::atomic<int> searches{0};
  std::atomic<int> categoryRequests{0};
  std::atomic<bool> fails{false};
  std::atomic<bool> hidesTotal{false};
  std::atomic<int> passesOver{0}; // every so many of what it has

private:
  const std::string _picture;
  std::mutex _mutex;
  PhOnlineAssetQuery _last;
};

class PhOnlineAssetsPanelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    // What is agreed to is kept there.
    config.userDir = text(userFolder());
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    std::error_code ignored;
    fs::remove_all(userFolder(), ignored);
  }
  // Of this process: the tests run side by side.
  static const fs::path &userFolder() {
    static const fs::path folder =
        fs::temp_directory_path() / ("PhOnlineAssetsPanelTest_user" +
                                     std::to_string(std::random_device{}()));
    return folder;
  }

  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhOnlineAssetsPanelTest_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top / "project/assets");
    ASSERT_TRUE(PhProject::create(text(top / "project"), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(text(top / "project")), nullptr);

    QImage red(64, 48, QImage::Format_RGB32);
    red.fill(QColor("#c0392b"));
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    ASSERT_TRUE(red.save(&buffer, "PNG"));
    web.get("/red.png",
            [this, body = png.toStdString()](const PhHttpServer::Request &,
                                             PhHttpServer::Reply &reply) {
              while (isSlow)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
              reply.set(200, body, "image/png");
            });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    site = std::make_shared<Site>(
        "http://127.0.0.1:" + std::to_string(web.port()) + "/red.png");
    model = std::make_unique<PhOnlineAssetsModel>();
    QObject::connect(model.get(), &PhOnlineAssetsModel::added,
                     [this](const QString &path) { added = path; });
    QObject::connect(model.get(), &PhOnlineAssetsModel::shown,
                     [this](const QString &path) { shown = path; });
  }
  void TearDown() override {
    isSlow = false;
    panel.reset();
    model.reset();
    sources().removeSource("Site");
    web.stop();
    PhEngine::instance().closeProject();
    fs::remove_all(top);
    EXPECT_EQ(warnings.toStdString(), "");
  }

  static PhAssetSourceServer &sources() {
    return PhEngine::instance().getSubsystem<PhAssetSourceServer>();
  }
  static std::string text(const fs::path &path) {
    return PhFilePath::toUtf8(path);
  }
  template <typename F> static bool until(F isSo) {
    return QTest::qWaitFor(isSo, 10000);
  }
  // As the panel comes up in the editor.
  void bringUp() {
    model->follow(&widget);
    widget.show();
  }
  bool ready() {
    return until([this] { return model->state() == "ready"; });
  }

  void open() {
    ASSERT_TRUE(theme.load(qEnvironmentVariable("PH_PANEL_THEME", "dark")));
    qmlRegisterSingletonType<QObject>(
        "Phantom", 1, 0, "Theme",
        [this](QQmlEngine *, QJSEngine *) -> QObject * {
          QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
          return &theme;
        });
    engine.addImageProvider("phicon", new PhIconProvider);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("editorState", &editor);
    engine.rootContext()->setContextProperty("editor", &menu);
    engine.rootContext()->setContextProperty("onlineAssetsModel", model.get());
    QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                     [this](const QList<QQmlError> &errors) {
                       for (const QQmlError &error : errors)
                         warnings += error.toString() + "\n";
                     });
    QQmlComponent component(
        &engine, QUrl("qrc:/src/onlineassets/OnlineAssetsPanel.qml"));
    ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr);
    panel->setParentItem(window.contentItem());
    window.show();
    window.resize(560, 420);
    panel->setSize(QSizeF(560, 420));
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }
  void picture(const char *variable) {
    QTest::qWait(100); // the pictures are read beside
    if (const QString file = qEnvironmentVariable(variable); !file.isEmpty())
      EXPECT_TRUE(window.grabWindow().save(file));
  }
  QQuickItem *item(const char *name) {
    return panel->findChild<QQuickItem *>(name);
  }
  void pick(const char *name, const QString &choice) {
    menu.choice = choice;
    ASSERT_TRUE(QMetaObject::invokeMethod(item(name), "open"));
    EXPECT_TRUE(menu.offered.contains(choice))
        << menu.offered.join(", ").toStdString();
    ASSERT_TRUE(ready());
  }
  // What a panel this wide shows is in it and does not lie over another.
  void expectRowsFit(int width) {
    panel->setSize(QSizeF(width, 420));
    window.grabWindow();
    for (const auto &row : {std::vector{"source", "account", "search"},
                            std::vector{"kind", "category", "license", "sort"},
                            std::vector{"autoScale", "modelScale"}}) {
      double end = 0.0;
      for (const char *name : row) {
        QQuickItem *each = item(name);
        ASSERT_NE(each, nullptr) << name;
        if (!each->isVisible())
          continue;
        const QRectF at = each->mapRectToItem(
            panel.get(), QRectF(0.0, 0.0, each->width(), each->height()));
        EXPECT_GE(at.left(), end) << name << " at " << width;
        EXPECT_GT(at.width(), 20.0) << name << " at " << width;
        end = at.right();
      }
      EXPECT_LE(end, width);
    }
    panel->setSize(QSizeF(560, 420));
  }
  // A panel docked small has what agrees to a licence in sight too.
  void expectAnswerInSmallPanel(const char *variable) {
    panel->setSize(QSizeF(260, 190));
    picture(variable);
    const QRectF agree = item("agree")->mapRectToItem(
        panel.get(), item("agree")->boundingRect());
    EXPECT_TRUE(panel->boundingRect().contains(agree))
        << agree.x() << ", " << agree.y() << " + " << agree.width() << " x "
        << agree.height();
    panel->setSize(QSizeF(560, 420));
  }

  fs::path top;
  PhHttpServer web;
  std::atomic<bool> isSlow{false};
  std::shared_ptr<Site> site;
  PhTheme theme;
  Editor editor;
  Menu menu;
  QWidget widget;
  std::unique_ptr<PhOnlineAssetsModel> model;
  QString added;
  QString shown;
  QString warnings;
  QQmlEngine engine;
  QQuickWindow window;
  std::unique_ptr<QQuickItem> panel;
};

TEST_F(PhOnlineAssetsPanelTest, ItAsksOnceItIsUpAndFollowsItsSources) {
  open();
  EXPECT_TRUE(item("cover")->isVisible());
  picture("PH_PANEL_IMAGE_EMPTY");
  sources().addSource(site);
  EXPECT_EQ(model->source(), "Site");
  EXPECT_FALSE(item("cover")->isVisible());
  QTest::qWait(50);
  EXPECT_EQ(site->searches, 0);
  bringUp();
  ASSERT_TRUE(ready());
  EXPECT_EQ(site->searches, 1);
  EXPECT_EQ(model->kinds(), (QStringList{"", "Model", "Environment"}));
  EXPECT_EQ(item("credit")->property("text"), "Powered by Site");
  EXPECT_EQ(model->total(), 100);
  EXPECT_TRUE(until([this] {
    return !model->data(model->index(59), PhOnlineAssetsModel::PictureRole)
                .toString()
                .isEmpty();
  }));

  // The first one is drawn: red, in the middle of its tile.
  EXPECT_TRUE(until([this] {
    const QColor seen = window.grabWindow().pixelColor(
        QPoint(70, 100) * window.devicePixelRatio());
    return seen.red() > 150 && seen.green() < 100;
  })) << model->data(model->index(0), PhOnlineAssetsModel::PictureRole)
             .toString()
             .toStdString();
  picture("PH_PANEL_IMAGE_READY");

  // The end of the list brings the rest of it.
  EXPECT_EQ(model->rowCount(), 60);
  QMetaObject::invokeMethod(item("grid"), "positionViewAtEnd");
  EXPECT_TRUE(until([this] { return model->rowCount() == 100; }));

  model->setKind("Model");
  ASSERT_TRUE(ready());
  EXPECT_EQ(model->rowCount(), 3);
  // Typed letter by letter, it is asked for once.
  const int before = site->searches;
  for (const char *typed : {"n", "no", "nothing"})
    model->setSearch(typed);
  EXPECT_EQ(model->state(), "searching");
  ASSERT_TRUE(ready());
  EXPECT_EQ(site->searches, before + 1);
  EXPECT_EQ(model->rowCount(), 0);

  sources().removeSource("Site");
  EXPECT_TRUE(model->sources().isEmpty());
  EXPECT_TRUE(item("cover")->isVisible());
}

// The next page starts where the site says, not after what is shown.
TEST_F(PhOnlineAssetsPanelTest, ASiteMayPassOverSomeOfWhatItHas) {
  site->passesOver = 10;
  sources().addSource(site);
  bringUp();
  ASSERT_TRUE(ready());
  EXPECT_EQ(model->rowCount(), 54);
  ASSERT_TRUE(model->canFetchMore({}));
  model->fetchMore({});
  ASSERT_TRUE(ready());
  ASSERT_EQ(model->rowCount(), 90);
  EXPECT_EQ(
      model->data(model->index(54), PhOnlineAssetsModel::NameRole).toString(),
      "Sky 61");
  EXPECT_FALSE(model->canFetchMore({}));
  EXPECT_EQ(site->searches, 2);
}

// Then those shown are counted, and that there are more is said.
TEST_F(PhOnlineAssetsPanelTest, ASiteMayNotSayHowManyThereAre) {
  site->hidesTotal = true;
  sources().addSource(site);
  bringUp();
  ASSERT_TRUE(ready());
  EXPECT_EQ(model->total(), 60);
  EXPECT_FALSE(model->isTotalKnown());
  ASSERT_TRUE(model->canFetchMore({}));
  model->fetchMore({});
  ASSERT_TRUE(ready());
  EXPECT_EQ(model->total(), 100);
  EXPECT_TRUE(model->isTotalKnown());
  EXPECT_FALSE(model->canFetchMore({}));
}

TEST_F(PhOnlineAssetsPanelTest, TheChosenOneBecomesTheProjects) {
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  EXPECT_FALSE(item("add")->isVisible());
  model->choose("sky7");
  EXPECT_FALSE(item("add")->isEnabled());
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_EQ(model->variant(), 1); // 2k
  EXPECT_EQ(item("chosenName")->property("text"), "Sky 7");
  EXPECT_EQ(item("chosenOrigin")->property("text"), "CC0-1.0, by Ann, Ben");
  EXPECT_TRUE(item("chosenPage")->isVisible());
  EXPECT_EQ(item("chosenPage")->property("text"), "View on Site");
  EXPECT_EQ(item("chosenPage")->property("url"), "https://example.com/sky");
  EXPECT_EQ(model->data(model->index(0), PhOnlineAssetsModel::LicenseRole),
            "CC0");
  picture("PH_PANEL_IMAGE");

  model->setVariant(0);
  ASSERT_TRUE(QMetaObject::invokeMethod(item("add"), "click"));
  EXPECT_EQ(model->fetching(), "Sky 7");
  ASSERT_TRUE(until([this] { return !added.isEmpty(); }))
      << model->fetchError().toStdString();
  EXPECT_EQ(PhFilePath::shorten(added.toStdString()),
            "assets://Online Assets/sky7_1k.asset");
  EXPECT_EQ(model->fetching(), "");

  // Once more, it is only shown.
  const QString first = std::exchange(added, {});
  model->addToProject();
  EXPECT_EQ(added, "");
  EXPECT_EQ(shown, first);
  EXPECT_EQ(model->fetching(), "");

  // The next one is offered in the size that was picked.
  model->choose("sky8");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_EQ(model->variant(), 0);
}

TEST_F(PhOnlineAssetsPanelTest, WhatTheProjectHasIsMarked) {
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  const auto marked = [this] {
    std::vector<int> rows;
    for (int row = 0; row < model->rowCount(); ++row)
      if (model->data(model->index(row), PhOnlineAssetsModel::InProjectRole)
              .toBool())
        rows.push_back(row);
    return rows;
  };
  // Of the first few tiles, those with a mark in sight.
  const auto marksShown = [this] {
    int count = 0;
    const auto all = item("grid")
                         ->property("contentItem")
                         .value<QQuickItem *>()
                         ->childItems();
    for (QQuickItem *tile : all)
      if (auto *mark = tile->findChild<QQuickItem *>("inProject"))
        count += mark->isVisible();
    return count;
  };
  const std::vector<int> none;
  EXPECT_EQ(marked(), none);
  EXPECT_EQ(marksShown(), 0);

  model->choose("sky2");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  model->setVariant(2); // 4k
  EXPECT_EQ(item("add")->property("text"), "Add to Project");
  ASSERT_TRUE(QMetaObject::invokeMethod(item("add"), "click"));
  ASSERT_TRUE(until([this] { return !added.isEmpty(); }));
  ASSERT_TRUE(until([&] { return marked() == std::vector{2}; }));
  EXPECT_EQ(marksShown(), 1);
  EXPECT_TRUE(model->isInProject());
  EXPECT_EQ(item("add")->property("text"), "Show in Project");
  EXPECT_TRUE(item("variant")
                  ->property("currentText")
                  .toString()
                  .startsWith("\u2713 4k"));
  picture("PH_PANEL_IMAGE_IN_PROJECT");
  ASSERT_TRUE(QMetaObject::invokeMethod(item("add"), "click"));
  EXPECT_EQ(shown, added);

  // Another size of it can still be had.
  model->setVariant(0);
  EXPECT_FALSE(model->isInProject());
  EXPECT_EQ(item("add")->property("text"), "Add to Project");
  EXPECT_TRUE(item("add")->isEnabled());

  // Chosen again it is in the size the project has, and the next one in the
  // size that was picked.
  model->choose("sky3");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_EQ(model->variant(), 0);
  model->choose("sky2");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_EQ(model->variant(), 2);
  model->choose("sky3");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_EQ(model->variant(), 0);

  // It goes by the project that is open.
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(PhProject::create(text(top / "other"), "Other"));
  ASSERT_NE(PhEngine::instance().openProject(text(top / "other")), nullptr);
  EXPECT_TRUE(until([&] { return marked() == none; }));
  ASSERT_NE(PhEngine::instance().openProject(text(top / "project")), nullptr);
  EXPECT_TRUE(until([&] { return marked() == std::vector{2}; }));

  ASSERT_TRUE(assets.deleteAsset(added.toStdString()));
  EXPECT_TRUE(until([&] { return marked() == none; }));
  EXPECT_EQ(marksShown(), 0);
}

// Those nobody may take out again are shown to who agreed to that, and only for
// as long as the licence is the one they saw.
TEST_F(PhOnlineAssetsPanelTest, ALicenceIsAgreedToBeforeItsAssetsAreShown) {
  site->isSelling = true;
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  const auto isProtected = [this](int row) {
    return model->data(model->index(row), PhOnlineAssetsModel::ProtectedRole)
        .toBool();
  };
  EXPECT_FALSE(isProtected(1));
  ASSERT_TRUE(item("withRestricted")->isVisible());
  EXPECT_FALSE(item("terms")->isVisible());

  // Asked, and not yet agreed.
  ASSERT_TRUE(QMetaObject::invokeMethod(item("withRestricted"), "click"));
  EXPECT_TRUE(item("terms")->isVisible());
  EXPECT_FALSE(model->withRestricted());
  picture("PH_PANEL_IMAGE_TERMS");
  expectAnswerInSmallPanel("PH_PANEL_IMAGE_TERMS_SMALL");
  ASSERT_TRUE(QMetaObject::invokeMethod(item("withRestricted"), "click"));
  EXPECT_FALSE(item("terms")->isVisible());
  EXPECT_FALSE(model->withRestricted());
  EXPECT_FALSE(item("withRestricted")->property("checked").toBool());

  ASSERT_TRUE(QMetaObject::invokeMethod(item("withRestricted"), "click"));
  ASSERT_TRUE(QMetaObject::invokeMethod(item("agree"), "click"));
  EXPECT_TRUE(model->withRestricted());
  EXPECT_FALSE(item("terms")->isVisible());
  EXPECT_TRUE(item("withRestricted")->property("checked").toBool());
  ASSERT_TRUE(ready());
  EXPECT_FALSE(isProtected(0));
  EXPECT_TRUE(isProtected(1));
  model->choose("sky1");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_TRUE(item("chosenProtected")->isVisible());
  picture("PH_PANEL_IMAGE_PROTECTED");
  model->addToProject();
  ASSERT_TRUE(until([this] { return !added.isEmpty(); }));
  EXPECT_TRUE(PhAsset::load(added.toStdString()).origin.isProtected);

  // Remembered for the next time, but not for other terms.
  panel.reset();
  model = std::make_unique<PhOnlineAssetsModel>();
  EXPECT_TRUE(model->withRestricted());
  sources().removeSource("Site");
  site->version = "2027-01-01";
  sources().addSource(site);
  EXPECT_FALSE(model->withRestricted());
  sources().removeSource("Site");
  site->version = "2026-01-01";
  sources().addSource(site);
  EXPECT_TRUE(model->withRestricted());

  bringUp();
  ASSERT_TRUE(ready());
  model->choose("sky1");
  model->leaveRestrictedOut();
  EXPECT_FALSE(model->withRestricted());
  EXPECT_TRUE(model->chosen().isEmpty());
  ASSERT_TRUE(ready());
  EXPECT_FALSE(isProtected(1));
}

TEST_F(PhOnlineAssetsPanelTest, WhatIsNotForCommercialUseSaysSo) {
  site->isNonCommercial = true;
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  const auto isNonCommercial = [this](int row) {
    return model
        ->data(model->index(row), PhOnlineAssetsModel::NonCommercialRole)
        .toBool();
  };
  EXPECT_FALSE(isNonCommercial(1));
  ASSERT_TRUE(QMetaObject::invokeMethod(item("withRestricted"), "click"));
  ASSERT_TRUE(item("terms")->isVisible());
  picture("PH_PANEL_IMAGE_TERMS_NC");
  expectAnswerInSmallPanel("PH_PANEL_IMAGE_TERMS_NC_SMALL");
  ASSERT_TRUE(QMetaObject::invokeMethod(item("agree"), "click"));
  ASSERT_TRUE(ready());
  EXPECT_FALSE(isNonCommercial(0));
  EXPECT_TRUE(isNonCommercial(1));
  EXPECT_FALSE(model->data(model->index(0), PhOnlineAssetsModel::RestrictedRole)
                   .toBool());
  EXPECT_TRUE(model->data(model->index(1), PhOnlineAssetsModel::RestrictedRole)
                  .toBool());
  model->choose("sky1");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  EXPECT_TRUE(item("chosenNonCommercial")->isVisible());
  EXPECT_FALSE(item("chosenProtected")->isVisible());
  picture("PH_PANEL_IMAGE_NC");
  model->addToProject();
  ASSERT_TRUE(until([this] { return !added.isEmpty(); }));
  const PhAssetOrigin origin = PhAsset::load(added.toStdString()).origin;
  EXPECT_TRUE(origin.isNonCommercial);
  EXPECT_FALSE(origin.isProtected);

  model->leaveRestrictedOut();
  EXPECT_TRUE(model->chosen().isEmpty());
  ASSERT_TRUE(ready());
  EXPECT_FALSE(isNonCommercial(1));
}

TEST_F(PhOnlineAssetsPanelTest, WhatIsListedCanBeNarrowedAndSorted) {
  site->isFiltering = true;
  site->isNonCommercial = true;
  sources().addSource(site);
  open();
  EXPECT_FALSE(item("category")->isVisible());
  bringUp();
  ASSERT_TRUE(ready());
  ASSERT_TRUE(until([this] { return !model->categories().isEmpty(); }));
  EXPECT_TRUE(item("searchIcon")->isVisible());
  EXPECT_EQ(item("category")->property("currentText"), "All Categories");
  EXPECT_EQ(item("license")->property("currentText"), "All Licenses");
  EXPECT_EQ(item("sort")->property("currentText"), "Best Match");
  picture("PH_PANEL_IMAGE_FILTERS");
  expectRowsFit(260);

  pick("category", "Tables");
  EXPECT_EQ(site->last().category, "tables");
  EXPECT_EQ(item("category")->property("currentText"), "Tables");
  pick("license", "CC BY");
  EXPECT_EQ(site->last().license, "CC-BY-4.0");
  EXPECT_FALSE(menu.offered.contains("CC BY-NC"));
  pick("sort", "Newest");
  EXPECT_EQ(site->last().sort, PhOnlineAssetSort::Newest);
  EXPECT_EQ(site->last().category, "tables");

  // The licence to agree to can be chosen once it is agreed to, and is not
  // chosen any more once it is left out.
  model->agreeToLicense();
  pick("license", "CC BY-NC");
  EXPECT_EQ(site->last().license, "NC");
  model->leaveRestrictedOut();
  ASSERT_TRUE(ready());
  EXPECT_EQ(site->last().license, "");
  EXPECT_EQ(item("license")->property("currentText"), "All Licenses");

  // Each kind has categories of its own, asked for once.
  pick("category", "All Categories");
  EXPECT_EQ(site->last().category, "");
  pick("category", "Tables");
  pick("kind", "Environments");
  EXPECT_EQ(site->last().category, "");
  EXPECT_TRUE(until([this] { return site->categoryRequests == 2; }));
  EXPECT_FALSE(item("category")->isVisible());
  pick("kind", "All Kinds");
  EXPECT_TRUE(item("category")->isVisible());
  EXPECT_EQ(site->last().sort, PhOnlineAssetSort::Newest);
  EXPECT_EQ(site->categoryRequests, 2);

  ASSERT_TRUE(item("account")->isVisible());
  ASSERT_TRUE(QMetaObject::invokeMethod(item("account"), "click"));
  EXPECT_EQ(editor.asked, "SiteSettings");
}

TEST_F(PhOnlineAssetsPanelTest, AModelOfUnknownSizeIsScaled) {
  site->isFiltering = true;
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  EXPECT_FALSE(item("modelSize")->isVisible());
  model->choose("sky1");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  ASSERT_TRUE(item("modelSize")->isVisible());
  EXPECT_TRUE(item("autoScale")->property("checked").toBool());
  // Cut short only where there is no room for it, whatever a pixel of it is.
  auto *automatic = item("autoScale");
  const QFont usual = automatic->property("font").value<QFont>();
  for (const double apart : {0.0, 0.01, 0.03}) {
    QFont font = usual;
    font.setLetterSpacing(QFont::AbsoluteSpacing, apart);
    automatic->setProperty("font", font);
    window.grabWindow();
    const auto *text = automatic->property("contentItem").value<QQuickItem *>();
    ASSERT_NE(text, nullptr);
    EXPECT_FALSE(text->property("truncated").toBool())
        << automatic->width() << " of " << automatic->implicitWidth();
  }
  automatic->setProperty("font", usual);
  EXPECT_FALSE(item("modelScale")->isVisible());
  ASSERT_TRUE(QMetaObject::invokeMethod(item("autoScale"), "click"));
  EXPECT_FALSE(model->autoScalesModels());
  ASSERT_TRUE(item("modelScale")->isVisible());
  EXPECT_DOUBLE_EQ(item("modelScale")->property("value").toDouble(), 0.01);
  picture("PH_PANEL_IMAGE_SIZE");
  expectRowsFit(260);
  panel->setSize(QSizeF(260, 300));
  picture("PH_PANEL_IMAGE_SIZE_SMALL");
  panel->setSize(QSizeF(560, 420));

  ASSERT_TRUE(QMetaObject::invokeMethod(item("modelScale"), "commit",
                                        Q_ARG(double, 0.5)));
  model->addToProject();
  ASSERT_TRUE(until([this] { return !added.isEmpty(); }));
  EXPECT_DOUBLE_EQ(
      PhAsset::load(added.toStdString()).overrides.value("scale", 0.0), 0.5);

  // Remembered.
  panel.reset();
  model = std::make_unique<PhOnlineAssetsModel>();
  EXPECT_DOUBLE_EQ(model->modelScale(), 0.5);
  EXPECT_FALSE(model->autoScalesModels());
  model->setAutoScalesModels(true);
  model->setModelScale(0.01);
}

TEST_F(PhOnlineAssetsPanelTest, FetchingCanBeCancelledAndASiteCanFail) {
  sources().addSource(site);
  open();
  bringUp();
  ASSERT_TRUE(ready());
  model->choose("sky0");
  ASSERT_TRUE(until([this] { return model->variant() >= 0; }));
  ASSERT_TRUE(until([this] {
    return !model->data(model->index(0), PhOnlineAssetsModel::PictureRole)
                .toString()
                .isEmpty();
  }));
  isSlow = true;
  model->addToProject();
  EXPECT_EQ(model->fetching(), "Sky 0");
  picture("PH_PANEL_IMAGE_FETCHING");
  model->cancelFetching();
  EXPECT_EQ(model->fetching(), "");
  isSlow = false;
  QTest::qWait(200);
  EXPECT_EQ(added, "");
  EXPECT_EQ(model->fetchError(), "");
  model->addToProject();
  EXPECT_TRUE(until([this] { return !added.isEmpty(); }));

  site->fails = true;
  model->refresh();
  ASSERT_TRUE(until([this] { return model->state() == "failed"; }));
  EXPECT_EQ(model->error(), "cannot reach the site");
  picture("PH_PANEL_IMAGE_FAILED");
  site->fails = false;
  model->refresh();
  EXPECT_TRUE(ready());
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  PhEditor::configureQtQuickControlsStyle();
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhOnlineAssetsPanelTest.moc"

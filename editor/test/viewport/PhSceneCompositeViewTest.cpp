#include "viewport/PhSceneCompositeView.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "common/PhEditorState.hpp"
#include "common/PhIconProvider.hpp"
#include "common/PhSelectionModel.hpp"
#include "theme/PhTheme.hpp"
#include "viewport/PhScene2dView.hpp"
#include "viewport/PhScene3dView.hpp"
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhTransformGizmoComponent2d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhBoxToolLayerComponent.hpp>
#include <scene/composite/components/PhCropEditLayerComponent.hpp>
#include <scene/composite/components/PhGradientEditLayerComponent.hpp>
#include <scene/composite/components/PhPenLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhHoverProbe.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <chrono>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

namespace {
template <typename Predicate> bool waitUntil(Predicate predicate) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < 2000) {
    // What the editor's loop does when a scene steps: the views look.
    PhEditor::instance().updateEngine();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

// The panels of several scenes are in one QML engine.
TEST(PhScenePlaybackBarTest, EachPanelPlaysTheSceneItShows) {
  // The 3D view's navigation has settings.
  if (!PhEngine::instance().findSubsystem<PhSettingsServer>())
    PhEngine::instance().registerSubsystem(
        std::make_unique<PhSettingsServer>());
  PhTheme theme;
  ASSERT_TRUE(theme.load("dark"));
  PhEditorState state;
  QQmlEngine engine;
  PhIconProvider::install(&engine);
  engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
  engine.rootContext()->setContextProperty("theme", &theme);
  engine.rootContext()->setContextProperty("editorState", &state);
  QStringList asked;
  QObject::connect(&state, &PhEditorState::scenePlaybackRequested,
                   [&](const QString &sceneId, const QString &action) {
                     asked << sceneId + " " + action;
                   });

  struct Panel {
    std::unique_ptr<QObject> root;
    PhSceneView *view = nullptr;
    QObject *bar = nullptr;
  };
  const auto show = [&](const char *name, const char *sceneId) {
    Panel panel;
    QQmlComponent component(
        &engine, QUrl(QString("qrc:/src/viewport/%1.qml").arg(name)));
    panel.root.reset(component.create());
    EXPECT_NE(panel.root, nullptr) << component.errorString().toStdString();
    if (!panel.root)
      return panel;
    panel.view = panel.root->findChild<PhSceneView *>("sceneView");
    for (QObject *each : panel.root->findChildren<QObject *>())
      if (each->property("playState").isValid())
        panel.bar = each;
    if (auto *view = qobject_cast<PhScene3dView *>(panel.view))
      view->setSceneId(sceneId);
    else if (auto *view = qobject_cast<PhScene2dView *>(panel.view))
      view->setSceneId(sceneId);
    else if (auto *view = qobject_cast<PhSceneCompositeView *>(panel.view))
      view->setSceneId(sceneId);
    return panel;
  };
  std::vector<Panel> panels;
  panels.push_back(show("ViewportPanel3d", "one"));
  panels.push_back(show("ViewportPanel3d", "two"));
  panels.push_back(show("ViewportPanel2d", "three"));
  panels.push_back(show("ViewportPanelComposite", "four"));
  for (const Panel &panel : panels) {
    ASSERT_NE(panel.view, nullptr);
    ASSERT_NE(panel.bar, nullptr);
  }

  state.setSceneStates({{"one", "Running"}, {"three", "Paused"}});
  EXPECT_EQ(panels[0].bar->property("playState"), "Running");
  EXPECT_EQ(panels[1].bar->property("playState"), "Stopped");
  EXPECT_EQ(panels[2].bar->property("playState"), "Paused");
  EXPECT_EQ(panels[3].bar->property("playState"), "Stopped");
  for (const Panel &panel : panels)
    QMetaObject::invokeMethod(panel.bar, "request",
                              Q_ARG(QVariant, QString("play")));
  EXPECT_EQ(asked,
            QStringList({"one play", "two play", "three play", "four play"}));
  panels[0].view->clearScene();
  EXPECT_EQ(panels[0].bar->property("sceneId"), "");
}

// The button over a 3D view goes round its qualities, and shows which it is.
TEST(PhViewportPanel3dTest, TheQualityButtonGoesRound) {
  if (!PhEngine::instance().findSubsystem<PhSettingsServer>())
    PhEngine::instance().registerSubsystem(
        std::make_unique<PhSettingsServer>());
  PhTheme theme;
  ASSERT_TRUE(theme.load("dark"));
  PhEditorState state;
  QQmlEngine engine;
  PhIconProvider::install(&engine);
  engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
  engine.rootContext()->setContextProperty("theme", &theme);
  engine.rootContext()->setContextProperty("editorState", &state);
  QQmlComponent component(&engine,
                          QUrl("qrc:/src/viewport/ViewportPanel3d.qml"));
  const std::unique_ptr<QObject> root(component.create());
  ASSERT_NE(root, nullptr) << component.errorString().toStdString();
  auto *view = root->findChild<PhScene3dView *>("sceneView");
  auto *button = root->findChild<QObject *>("quality");
  ASSERT_NE(view, nullptr);
  ASSERT_NE(button, nullptr);

  EXPECT_EQ(view->quality(), PhScene3dView::Auto);
  EXPECT_FALSE(button->property("checked").toBool());
  QStringList icons;
  for (const int expected :
       {PhScene3dView::High, PhScene3dView::Fast, PhScene3dView::Auto}) {
    icons << button->property("icon").toString();
    QMetaObject::invokeMethod(button, "tapped");
    EXPECT_EQ(view->quality(), expected);
    EXPECT_EQ(button->property("checked").toBool(),
              expected != PhScene3dView::Auto);
  }
  EXPECT_EQ(icons.removeDuplicates(), 0);
  EXPECT_EQ(button->property("icon").toString(), icons.first());
}

// Each of the buttons beside it is a way to shade, clicked as a person does.
TEST(PhViewportPanel3dTest, EachShadingButtonShadesSo) {
  if (!PhEngine::instance().findSubsystem<PhSettingsServer>())
    PhEngine::instance().registerSubsystem(
        std::make_unique<PhSettingsServer>());
  PhTheme theme;
  ASSERT_TRUE(theme.load("dark"));
  PhEditorState state;
  QQmlEngine engine;
  PhIconProvider::install(&engine);
  engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
  engine.rootContext()->setContextProperty("theme", &theme);
  engine.rootContext()->setContextProperty("editorState", &state);
  QQmlComponent component(&engine,
                          QUrl("qrc:/src/viewport/ViewportPanel3d.qml"));
  QQuickWindow window;
  window.resize(600, 400);
  const std::unique_ptr<QObject> root(component.create());
  auto *panel = qobject_cast<QQuickItem *>(root.get());
  ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
  panel->setParentItem(window.contentItem());
  panel->setSize(QSizeF(window.size()));
  window.show();
  auto *view = root->findChild<PhScene3dView *>("sceneView");
  ASSERT_NE(view, nullptr);

  const auto buttonOf = [&](int mode) {
    const QString name = "shading" + QString::number(mode);
    QList<QQuickItem *> items{panel};
    for (qsizetype i = 0; i < items.size(); ++i) {
      if (items[i]->objectName() == name)
        return items[i];
      items << items[i]->childItems();
    }
    return static_cast<QQuickItem *>(nullptr);
  };
  EXPECT_EQ(view->shadingMode(), PhScene3dView::Full);
  float before = 0.0f;
  for (const int mode : {PhScene3dView::Wireframe, PhScene3dView::Solid,
                         PhScene3dView::Simple, PhScene3dView::Full}) {
    QQuickItem *button = buttonOf(mode);
    ASSERT_NE(button, nullptr) << mode;
    ASSERT_TRUE(waitUntil([&] { return button->mapToScene({}).x() > before; }))
        << "from the least to the most shaded";
    const QPointF at = button->mapToScene(
        QPointF(button->width() / 2.0, button->height() / 2.0));
    before = static_cast<float>(at.x());
    for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress,
                            QEvent::MouseButtonRelease}) {
      const bool isHeld = type == QEvent::MouseButtonPress;
      QMouseEvent event(type, at, window.mapToGlobal(at),
                        type == QEvent::MouseMove ? Qt::NoButton
                                                  : Qt::LeftButton,
                        isHeld ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
      QCoreApplication::sendEvent(&window, &event);
    }
    EXPECT_EQ(view->shadingMode(), mode);
    for (const int each : {PhScene3dView::Wireframe, PhScene3dView::Solid,
                           PhScene3dView::Simple, PhScene3dView::Full})
      EXPECT_EQ(buttonOf(each)->property("checked").toBool(), each == mode);
  }
}
class PhSceneCompositeViewTest
    : public ::testing::TestWithParam<std::tuple<bool, bool>> {};

TEST_P(PhSceneCompositeViewTest, SelectedLayerTracksEditableComponentChanges) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Layer");
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(std::get<0>(GetParam()));
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionEditable());

  std::shared_ptr<PhLayerComponent> component;
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  if (std::get<1>(GetParam()))
    component = shape;
  else
    component = std::make_shared<PhWarpLayerComponent>();
  int editableChanges = 0;
  QObject::connect(&view, &PhSceneCompositeView::selectionEditableChanged,
                   [&] { ++editableChanges; });
  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 1);
  EXPECT_EQ(selection.activeId(), nodeId);

  view.setToolMode(PhSceneCompositeView::Edit);
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Edit);

  runtime->runTaskSync(
      [&](PhScene &) { node->removeComponent(component.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionEditable() &&
           view.toolMode() == PhSceneCompositeView::Select;
  }));
  EXPECT_EQ(editableChanges, 2);

  runtime->runTaskSync([&](PhScene &) { node->addComponent(component); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_EQ(editableChanges, 3);
  EXPECT_EQ(selection.activeId(), nodeId);

  // A shape that is no path has no points: Edit gives way to Select.
  if (component == shape) {
    runtime->runTaskSync([&](PhScene &) {
      shape->setKind(PhShapeLayerComponent::Kind::Ellipse);
    });
    view.setToolMode(PhSceneCompositeView::Edit);
    EXPECT_TRUE(waitUntil(
        [&] { return view.toolMode() == PhSceneCompositeView::Select; }));
  }
  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeAndShapeModes, PhSceneCompositeViewTest,
                         ::testing::Combine(::testing::Bool(),
                                            ::testing::Bool()));

// Two clicks on a point of the path being edited are the path's: here they make
// its corner round.
TEST(PhSceneCompositeViewEditTest, ADoubleClickReachesTheShapeEditor) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Path");
  node->setSize({200.0f, 100.0f});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setKind(PhShapeLayerComponent::Kind::Path);
  shape->setVectorShape(PhVectorShape2d()); // corners at 0.2 and 0.8
  node->addComponent(shape);
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSize({400.0, 300.0});
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));

  // The one at 0.2 each way, the layer in the middle of the view.
  const QPointF corner(140.0, 180.0);
  runtime->runTaskSync([&](PhScene &) {
    scene->setViewportSize(400, 300);
    scene->setViewZoom(1.0f);
    scene->setViewOffset(0.0f, 0.0f);
  });
  const auto doubleClick = [&] {
    QMouseEvent event(QEvent::MouseButtonDblClick, corner, corner,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&view, &event);
    runtime->runTaskSync([](PhScene &) {});
  };
  doubleClick();
  EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::Linear)
      << "selecting, not editing";
  view.setToolMode(PhSceneCompositeView::Edit);
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents(); // brings the view its editor
  doubleClick();
  EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_TRUE(shape->vectorShape().outline().isSmooth(0));
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Edit);

  selection.clear();
  runtime->flush();
  view.clearScene();
}

// A path drawn with the pen: its layer is selected once it is done, by whatever
// finishes it, and undoing is the pen's while there is one.
class PhSceneCompositeViewPenTest : public ::testing::TestWithParam<bool> {};

TEST_P(PhSceneCompositeViewPenTest, WhatIsDrawnIsSelected) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *root = scene->rootLayer();
  scene->setSnapEnabled(false);
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(GetParam());
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSize({400.0, 300.0});
  view.setRuntime(runtime);
  view.setSceneId(scene->id());
  view.setSnapEnabled(false);
  view.setSelectionModel(&selection);
  runtime->runTaskSync([&](PhScene &) {
    scene->setViewportSize(400, 300);
    scene->setViewZoom(1.0f);
    scene->setViewOffset(0.0f, 0.0f);
  });
  const auto send = [&](QEvent::Type type, const QPointF &at) {
    const bool up = type == QEvent::MouseButtonRelease;
    QMouseEvent event(type, at, at, Qt::LeftButton,
                      up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&view, &event);
    runtime->runTaskSync([](PhScene &) {});
  };
  const auto click = [&](const QPointF &at) {
    send(QEvent::MouseButtonPress, at);
    send(QEvent::MouseButtonRelease, at);
  };
  const auto undoIsTaken = [&] {
    QKeyEvent key(QEvent::ShortcutOverride, Qt::Key_Z, Qt::ControlModifier);
    key.ignore();
    QCoreApplication::sendEvent(&view, &key);
    return key.isAccepted();
  };
  const auto layers = [&] {
    size_t count = 0;
    runtime->runTaskSync([&](PhScene &) { count = root->childCount(); });
    return count;
  };

  click({100.0, 100.0});
  EXPECT_EQ(layers(), 0u) << "the pen is not the tool yet";
  view.setToolMode(PhSceneCompositeView::Pen);
  EXPECT_FALSE(view.isDrawingPath());
  EXPECT_FALSE(undoIsTaken());

  // Closed by a click.
  click({100.0, 100.0});
  EXPECT_TRUE(view.isDrawingPath());
  EXPECT_TRUE(undoIsTaken());
  click({200.0, 100.0});
  click({200.0, 200.0});
  click({100.0, 100.0});
  EXPECT_FALSE(view.isDrawingPath());
  EXPECT_FALSE(undoIsTaken());
  EXPECT_TRUE(waitUntil([&] { return !selection.activeId().empty(); }));
  const std::string first = selection.activeId();
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Pen);
  EXPECT_EQ(layers(), 1u);

  // Done by a double click, whose second press makes no point.
  click({250.0, 100.0});
  click({300.0, 100.0});
  click({300.0, 50.0});
  view.takeBackPathPoint();
  click({350.0, 150.0});
  send(QEvent::MouseButtonDblClick, {350.0, 150.0});
  send(QEvent::MouseButtonRelease, {350.0, 150.0});
  EXPECT_FALSE(view.isDrawingPath());
  EXPECT_TRUE(waitUntil([&] { return selection.activeId() != first; }));
  const std::string second = selection.activeId();
  runtime->runTaskSync([&](PhScene &) {
    auto *layer = dynamic_cast<PhLayer *>(scene->findObjectById(second));
    ASSERT_NE(layer, nullptr);
    EXPECT_EQ(layer->getComponent<PhShapeLayerComponent>()
                  ->vectorShape()
                  .pointCount(),
              3u);
  });

  // Another tool does not lose the path.
  click({50.0, 250.0});
  click({150.0, 250.0});
  view.setToolMode(PhSceneCompositeView::Select);
  EXPECT_FALSE(view.isDrawingPath());
  EXPECT_TRUE(waitUntil([&] {
    return selection.activeId() != first && selection.activeId() != second;
  }));
  EXPECT_EQ(layers(), 3u);
  bool attached = true;
  runtime->runTaskSync([&](PhScene &) {
    attached = root->getComponent<PhPenLayerComponent>() != nullptr;
  });
  EXPECT_FALSE(attached);
  click({20.0, 20.0});
  EXPECT_EQ(layers(), 3u);

  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeModes, PhSceneCompositeViewPenTest,
                         ::testing::Bool());

// The panel as the window has it.
class PhSceneCompositeViewPanelTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(theme.load("dark"));
    PhIconProvider::install(&engine);
    QObject::connect(&engine, &QQmlEngine::warnings,
                     [this](const QList<QQmlError> &errors) {
                       for (const auto &error : errors)
                         warnings << error.toString();
                     });
    engine.rootContext()->setContextProperty("editor", &PhEditor::instance());
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("Theme", &theme); // the style's
    engine.rootContext()->setContextProperty("editorState", &state);
    QQmlComponent component(
        &engine, QUrl("qrc:/src/viewport/ViewportPanelComposite.qml"));
    panel.reset(qobject_cast<QQuickItem *>(component.create()));
    ASSERT_NE(panel, nullptr) << component.errorString().toStdString();
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join("\n").toStdString();
    view = panel->findChild<PhSceneCompositeView *>("sceneView");
    ASSERT_NE(view, nullptr);
    view->setRuntime(runtime);
    view->setSceneId(scene->id());
    view->setSnapEnabled(false);
    view->setSelectionModel(&selection);
  }
  void TearDown() override {
    EXPECT_TRUE(warnings.isEmpty()) << warnings.join("\n").toStdString();
    selection.clear();
    runtime->flush();
    if (view)
      view->clearScene();
  }

  bool key(Qt::Key which, Qt::KeyboardModifiers modifiers = {}) {
    return key(*view, which, modifiers);
  }
  bool key(QObject &to, Qt::Key which, Qt::KeyboardModifiers modifiers = {}) {
    QKeyEvent event(QEvent::KeyPress, which, modifiers);
    event.ignore();
    QCoreApplication::sendEvent(&to, &event);
    runtime->flush();
    return event.isAccepted();
  }
  void mouse(QEvent::Type type, const QPointF &at) {
    QMouseEvent event(type, at, at, Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton
                                                         : Qt::LeftButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(view, &event);
    runtime->flush();
  }
  void click(const QPointF &at) {
    mouse(QEvent::MouseButtonPress, at);
    mouse(QEvent::MouseButtonRelease, at);
  }

  // A delegate is found by its parent item: it is no child object of it.
  static QQuickItem *itemWithIcon(const QQuickItem &in, const QString &icon) {
    for (QQuickItem *child : in.childItems()) {
      if (child->property("icon").toString() == icon)
        return child;
      if (QQuickItem *found = itemWithIcon(*child, icon))
        return found;
    }
    return nullptr;
  }

  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *root = scene->rootLayer();
  std::shared_ptr<PhSceneRuntime> runtime =
      std::make_shared<PhSceneRuntime>(scene);
  PhSelectionModel selection;
  PhTheme theme;
  PhEditorState state;
  QStringList warnings;
  QQmlEngine engine;
  std::unique_ptr<QQuickItem> panel;
  PhSceneCompositeView *view = nullptr;
};

TEST_F(PhSceneCompositeViewPanelTest, ThePenDrawsByKeys) {
  EXPECT_FALSE(key(Qt::Key_Escape)) << "nobody's without the pen";
  EXPECT_TRUE(key(Qt::Key_P));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Pen);
  click({10.0, 10.0});
  click({60.0, 10.0});
  click({60.0, 60.0});
  click({90.0, 60.0});
  EXPECT_TRUE(key(Qt::Key_Z, Qt::ControlModifier));
  EXPECT_TRUE(key(Qt::Key_Backspace));
  EXPECT_TRUE(key(Qt::Key_Return));
  EXPECT_FALSE(view->isDrawingPath());
  ASSERT_EQ(root->childCount(), 1u);
  EXPECT_EQ(root->getChild(0)
                ->getComponent<PhShapeLayerComponent>()
                ->vectorShape()
                .pointCount(),
            2u);
  EXPECT_FALSE(key(Qt::Key_Return));

  click({200.0, 10.0});
  click({260.0, 10.0});
  EXPECT_TRUE(key(Qt::Key_Escape));
  EXPECT_EQ(root->childCount(), 2u);
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Pen);
  EXPECT_TRUE(key(Qt::Key_Escape));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Select);
}

TEST_F(PhSceneCompositeViewPanelTest, AShapeIsDraggedOutAndThenSelected) {
  EXPECT_TRUE(key(Qt::Key_O));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Ellipse);
  EXPECT_TRUE(key(Qt::Key_R));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Rectangle);

  // Let go of, the tool stays; without one it is put away.
  mouse(QEvent::MouseButtonPress, {10.0, 10.0});
  mouse(QEvent::MouseMove, {80.0, 60.0});
  EXPECT_TRUE(key(Qt::Key_Escape));
  mouse(QEvent::MouseButtonRelease, {80.0, 60.0});
  EXPECT_EQ(root->childCount(), 0u);
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Rectangle);
  EXPECT_TRUE(key(Qt::Key_Escape));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Select);

  // By its button.
  QQuickItem *button = itemWithIcon(*panel, "star");
  ASSERT_NE(button, nullptr);
  const auto tap = [&] { QMetaObject::invokeMethod(button, "tapped"); };
  tap();
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Star);
  tap();
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Select);
  tap();
  mouse(QEvent::MouseButtonPress, {10.0, 10.0});
  mouse(QEvent::MouseMove, {80.0, 60.0});
  mouse(QEvent::MouseButtonRelease, {80.0, 60.0});
  EXPECT_TRUE(waitUntil([&] { return !selection.activeId().empty(); }));
  ASSERT_EQ(root->childCount(), 1u);
  PhLayer *layer = root->getChild(0);
  EXPECT_EQ(selection.activeId(), layer->id());
  EXPECT_EQ(layer->getComponent<PhShapeLayerComponent>()->kind(),
            PhShapeLayerComponent::Kind::Star);
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Select);
  EXPECT_EQ(root->getComponent<PhBoxToolLayerComponent>(), nullptr);
  EXPECT_FALSE(view->isWriting());
}

TEST_F(PhSceneCompositeViewPanelTest, ATextIsWrittenWhereItIs) {
  panel->setSize({800.0, 600.0});
  runtime->runTaskSync([&](PhScene &) {
    scene->setViewportSize(800, 600);
    scene->setViewZoom(1.0f);
    scene->setViewOffset(0.0f, 0.0f);
  });
  auto *box = panel->findChild<QQuickItem *>("writtenText");
  ASSERT_NE(box, nullptr);
  EXPECT_FALSE(box->isVisible());

  EXPECT_TRUE(key(Qt::Key_T));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Text);
  click({300.0, 200.0});
  EXPECT_TRUE(waitUntil([&] { return view->isWriting(); }));
  EXPECT_EQ(view->toolMode(), PhSceneCompositeView::Select);
  ASSERT_EQ(root->childCount(), 1u);
  PhLayer *layer = root->getChild(0);
  auto *text = layer->getComponent<PhTextLayerComponent>();
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(selection.activeId(), layer->id());
  EXPECT_TRUE(box->isVisible());
  EXPECT_EQ(box->property("text").toString(), "Text");
  EXPECT_EQ(box->property("selectedText").toString(), "Text");
  EXPECT_TRUE(waitUntil([&] { return view->viewZoom() == 1.0f; }));
  EXPECT_NEAR(view->writingRect().left(), 300.0, 1.0);
  EXPECT_NEAR(view->writingRect().center().y(), 200.0, 1.0);

  // As it is typed.
  const QRectF before = view->writingRect();
  const std::string typed = "\xe3\x83\x86\xe3\x83\xad\xe3\x83\x83\xe3\x83\x97";
  box->setProperty("text", QString::fromStdString(typed));
  runtime->flush();
  EXPECT_EQ(text->text(), typed);
  EXPECT_TRUE(waitUntil([&] { return view->writingRect() != before; }));
  EXPECT_NEAR(view->writingRect().left(), 300.0, 1.0);
  EXPECT_TRUE(key(*box, Qt::Key_Escape));
  EXPECT_FALSE(view->isWriting());
  EXPECT_FALSE(box->isVisible());
  EXPECT_EQ(text->text(), typed);

  // Two clicks on it write it again, and a press beside it is done with that.
  const QPointF on(310.0, 200.0);
  click(on);
  mouse(QEvent::MouseButtonDblClick, on);
  mouse(QEvent::MouseButtonRelease, on);
  EXPECT_TRUE(waitUntil([&] { return view->isWriting(); }));
  box->setProperty("text", "Two");
  click({20.0, 500.0});
  EXPECT_TRUE(waitUntil([&] { return !view->isWriting(); }));
  runtime->flush();
  EXPECT_EQ(text->text(), "Two");
  EXPECT_TRUE(waitUntil([&] { return selection.activeId() != layer->id(); }));

  // As something else is selected, by whatever does it.
  selection.selectObjectId(PhSelectionModel::Kind::Node, layer->id(),
                           scene->id());
  const QPointF middle(static_cast<qreal>(layer->position().x()) + 400.0,
                       200.0);
  mouse(QEvent::MouseButtonDblClick, middle);
  mouse(QEvent::MouseButtonRelease, middle);
  EXPECT_TRUE(waitUntil([&] { return view->isWriting(); }));
  selection.clear();
  EXPECT_TRUE(waitUntil([&] { return !view->isWriting(); }));
}

class PhSceneCompositeViewCropTest : public ::testing::TestWithParam<bool> {};

// Crop is there for a picture that can be cropped, puts the crop tool on it,
// and gives way to Select once the picture is gone -- not an empty overlay.
TEST_P(PhSceneCompositeViewCropTest, CropModeFollowsTheSelectedPicture) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Picture");
  const std::string nodeId = node->id();
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(GetParam());
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, nodeId, scene->id());
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  EXPECT_FALSE(view.selectionCroppable());

  // A warp alone is editable but has no picture to crop.
  auto warp = std::make_shared<PhWarpLayerComponent>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(warp); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionEditable(); }));
  EXPECT_FALSE(view.selectionCroppable());

  auto sprite = std::make_shared<PhSpriteLayerComponent>();
  runtime->runTaskSync([&](PhScene &) { node->addComponent(sprite); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionCroppable(); }));

  view.setToolMode(PhSceneCompositeView::Crop);
  bool attached = false;
  EXPECT_TRUE(waitUntil([&] {
    runtime->runTaskSync([&](PhScene &) {
      attached = node->getComponent<PhCropEditLayerComponent>() != nullptr;
    });
    return attached;
  }));
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Crop);

  runtime->runTaskSync([&](PhScene &) { node->removeComponent(sprite.get()); });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionCroppable() &&
           view.toolMode() == PhSceneCompositeView::Select;
  }));
  runtime->runTaskSync([&](PhScene &) {
    attached = node->getComponent<PhCropEditLayerComponent>() != nullptr;
  });
  EXPECT_FALSE(attached) << "the crop tool left with the mode";

  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

// Gradient is there for a layer that has one, stays for another one with it,
// and gives way to Select once there is none.
TEST_P(PhSceneCompositeViewCropTest, GradientModeFollowsTheSelectedGradient) {
  auto scene = std::make_shared<PhSceneComposite>();
  const auto add = [&](const char *name, PhShapeLayerComponent::Fill fill) {
    auto *node = scene->rootLayer()->createChild(name);
    node->setSize({200.0f, 100.0f});
    auto shape = std::make_shared<PhShapeLayerComponent>();
    shape->setFill(fill);
    node->addComponent(shape);
    return node;
  };
  using Fill = PhShapeLayerComponent::Fill;
  auto *plain = add("Plain", Fill::Solid);
  auto *first = add("First", Fill::Linear);
  auto *second = add("Second", Fill::Radial);
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(GetParam());
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  const auto select = [&](PhLayer *node) {
    selection.selectObjectId(PhSelectionModel::Kind::Node, node->id(),
                             scene->id());
  };
  const auto toolOn = [&](PhLayer *node) {
    PhGradientEditLayerComponent *tool = nullptr;
    runtime->runTaskSync([&](PhScene &) {
      tool = node->getComponent<PhGradientEditLayerComponent>();
    });
    return tool;
  };
  // Asked for where there is none: Select.
  select(plain);
  view.setToolMode(PhSceneCompositeView::Gradient);
  EXPECT_TRUE(waitUntil(
      [&] { return view.toolMode() == PhSceneCompositeView::Select; }));
  EXPECT_FALSE(view.selectionHasGradient());

  // The switch follows the fill of the layer that is selected.
  auto *shape = plain->getComponent<PhShapeLayerComponent>();
  runtime->runTaskSync([&](PhScene &) { shape->setFill(Fill::Angular); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionHasGradient(); }));
  runtime->runTaskSync([&](PhScene &) { shape->setEnabled(false); });
  EXPECT_TRUE(waitUntil([&] { return !view.selectionHasGradient(); }));
  runtime->runTaskSync([&](PhScene &) { shape->setEnabled(true); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionHasGradient(); }));

  view.setToolMode(PhSceneCompositeView::Gradient);
  EXPECT_TRUE(waitUntil([&] { return toolOn(plain) != nullptr; }));
  select(first);
  EXPECT_TRUE(waitUntil([&] { return toolOn(first) != nullptr; }));
  EXPECT_FALSE(toolOn(plain)) << "one tool, on the layer selected";
  select(second);
  EXPECT_TRUE(waitUntil([&] { return toolOn(second) != nullptr; }));
  EXPECT_EQ(view.toolMode(), PhSceneCompositeView::Gradient);

  runtime->runTaskSync([&](PhScene &) {
    second->getComponent<PhShapeLayerComponent>()->setFill(Fill::Solid);
  });
  EXPECT_TRUE(waitUntil([&] {
    return !view.selectionHasGradient() &&
           view.toolMode() == PhSceneCompositeView::Select;
  }));
  EXPECT_FALSE(toolOn(second));

  // Or that of the outline of a text, once it has one.
  auto *title = scene->rootLayer()->createChild("Title");
  auto text = std::make_shared<PhTextLayerComponent>();
  text->setOutlineFill(Fill::Linear);
  runtime->runTaskSync([&](PhScene &) { title->addComponent(text); });
  select(title);
  EXPECT_FALSE(view.selectionHasGradient());
  runtime->runTaskSync([&](PhScene &) { text->setOutlineWidth(4.0f); });
  EXPECT_TRUE(waitUntil([&] { return view.selectionHasGradient(); }));
  view.setToolMode(PhSceneCompositeView::Gradient);
  EXPECT_TRUE(waitUntil([&] { return toolOn(title) != nullptr; }));

  selection.clear();
  runtime->setThreaded(false);
  runtime->flush();
  view.clearScene();
}

// Two clicks on a colour of the gradient have the panel ask for another, once
// the button is up, and Delete is the chosen colour's.
TEST(PhSceneCompositeViewGradientTest, AColourIsAskedForAndTakenAway) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->rootLayer()->createChild("Shape");
  node->setSize({200.0f, 100.0f});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setFill(PhShapeLayerComponent::Fill::Linear);
  const PhColor middle(0.0f, 1.0f, 0.0f, 0.5f);
  shape->setFillGradient(PhGradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f)},
                                     {0.25f, middle},
                                     {1.0f, PhColor(0.0f, 0.0f, 1.0f)}}));
  node->addComponent(shape);
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  runtime->setThreaded(false);
  PhSelectionModel selection;
  PhSceneCompositeView view;
  view.setSize(QSizeF(800, 600));
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, node->id(),
                           scene->id());
  view.setToolMode(PhSceneCompositeView::Gradient);
  PhGradientEditLayerComponent *tool = nullptr;
  ASSERT_TRUE(waitUntil([&] {
    runtime->runTaskSync([&](PhScene &) {
      tool = node->getComponent<PhGradientEditLayerComponent>();
    });
    return tool != nullptr;
  }));
  std::vector<QColor> asked;
  QObject::connect(&view, &PhSceneCompositeView::gradientColorRequested,
                   [&](const QColor &color) { asked.push_back(color); });
  QPointF at;
  runtime->runTaskSync([&](PhScene &) {
    PhVector2f local;
    ASSERT_TRUE(tool->stopAt(1, local));
    const PhMatrix4f &m = node->renderMatrix();
    const PhVector2f seen = scene->worldToViewport(
        {m(0, 0) * local.x() + m(0, 1) * local.y() + m(0, 3),
         m(1, 0) * local.x() + m(1, 1) * local.y() + m(1, 3)});
    at = QPointF(seen.x(), seen.y());
  });
  const auto send = [&](QEvent::Type type) {
    const bool up = type == QEvent::MouseButtonRelease;
    QMouseEvent event(type, at, at, Qt::LeftButton,
                      up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&view, &event);
    runtime->runTaskSync([](PhScene &) {});
    QCoreApplication::processEvents();
  };
  // Under the mouse, until that leaves.
  const auto hover = [&](QEvent::Type type) {
    QHoverEvent event(type, at, at, at);
    QCoreApplication::sendEvent(&view, &event);
    runtime->runTaskSync([](PhScene &) {});
    return tool->desiredCursor();
  };
  EXPECT_TRUE(waitUntil([&] {
    return hover(QEvent::HoverMove) == PhCursorShape::Move &&
           view.cursor().shape() == Qt::SizeAllCursor;
  }));
  EXPECT_TRUE(waitUntil(
      [&] { return hover(QEvent::HoverLeave) == PhCursorShape::Default; }));

  send(QEvent::MouseButtonPress);
  send(QEvent::MouseButtonRelease);
  send(QEvent::MouseButtonPress);
  send(QEvent::MouseButtonDblClick);
  EXPECT_TRUE(asked.empty()) << "the button is still down";
  send(QEvent::MouseButtonRelease);
  EXPECT_TRUE(waitUntil([&] { return !asked.empty(); }));
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_NEAR(asked[0].greenF(), 1.0, 1e-3);
  EXPECT_NEAR(asked[0].alphaF(), 0.5, 1e-3);

  view.setGradientColor(QColor::fromRgbF(1.0f, 1.0f, 0.0f, 1.0f));
  runtime->runTaskSync([&](PhScene &) {
    const PhGradient gradient = shape->fillGradient();
    ASSERT_EQ(gradient.stops().size(), 3u);
    EXPECT_EQ(gradient.stops()[1].color, PhColor(1.0f, 1.0f, 0.0f, 1.0f));
  });
  view.deleteEditSelection();
  runtime->runTaskSync([&](PhScene &) {
    EXPECT_EQ(shape->fillGradient().stops().size(), 2u);
    EXPECT_NE(scene->findObjectById(node->id()), nullptr);
  });
  selection.clear();
  runtime->flush();
  view.clearScene();
}

// A pointer over a canvas that stands still: drawn again when what is outlined
// changes, and not on the way.
TEST(PhSceneCompositeViewHoverTest, OnlyAnotherLayerUnderThePointerIsDrawn) {
  auto scene = std::make_shared<PhSceneComposite>();
  auto *layer = scene->rootLayer()->createChild("Layer");
  layer->setSize({200.0f, 100.0f});
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  PhSceneCompositeView view;
  view.setSize({400.0, 300.0});
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  runtime->runTaskSync([&](PhScene &) {
    scene->setViewportSize(400, 300);
    scene->setViewZoom(1.0f);
    scene->setViewOffset(0.0f, 0.0f);
  });
  PhHoverProbe probe(*runtime, view, *layer);

  EXPECT_FALSE(probe.isDrawnFor({20.0, 150.0}));
  EXPECT_FALSE(probe.isDrawnFor({60.0, 150.0}));
  EXPECT_TRUE(probe.isDrawnFor({150.0, 150.0})) << "onto it";
  EXPECT_EQ(scene->hoverLayer(), layer);
  EXPECT_FALSE(probe.isDrawnFor({200.0, 150.0})) << "along it";
  EXPECT_FALSE(probe.isDrawnFor({250.0, 160.0}));
  EXPECT_TRUE(probe.isDrawnFor({350.0, 150.0})) << "off it";
  EXPECT_EQ(scene->hoverLayer(), nullptr);

  // What the pen would draw goes along with the pointer.
  view.setToolMode(PhSceneCompositeView::Pen);
  probe.settle();
  EXPECT_TRUE(probe.isDrawnFor({200.0, 150.0}));
  EXPECT_TRUE(probe.isDrawnFor({210.0, 150.0}));

  runtime->flush();
  view.clearScene();
}

// The same for the tools with something to take hold of: drawn for the one
// that lights up, and when it goes out.
TEST(PhSceneCompositeViewHoverTest, OnlyWhatAToolLightsUpIsDrawn) {
  struct Case {
    const char *name;
    PhSceneCompositeView::ToolMode mode;
    std::vector<std::shared_ptr<PhLayerComponent>> components;
  };
  auto path = std::make_shared<PhShapeLayerComponent>();
  path->setKind(PhShapeLayerComponent::Kind::Path);
  path->setVectorShape(PhVectorShape2d());
  auto filled = std::make_shared<PhShapeLayerComponent>();
  filled->setFill(PhShapeLayerComponent::Fill::Linear);
  const Case cases[] = {
      {"path", PhSceneCompositeView::Edit, {path}},
      {"warp",
       PhSceneCompositeView::Edit,
       {std::make_shared<PhSpriteLayerComponent>(),
        std::make_shared<PhWarpLayerComponent>()}},
      {"crop",
       PhSceneCompositeView::Crop,
       {std::make_shared<PhSpriteLayerComponent>()}},
      {"gradient", PhSceneCompositeView::Gradient, {filled}},
  };
  for (const Case &each : cases) {
    SCOPED_TRACE(each.name);
    auto scene = std::make_shared<PhSceneComposite>();
    auto *layer = scene->rootLayer()->createChild("Layer");
    layer->setSize({200.0f, 100.0f});
    for (const auto &component : each.components)
      layer->addComponent(component);
    auto runtime = std::make_shared<PhSceneRuntime>(scene);
    PhSelectionModel selection;
    PhSceneCompositeView view;
    view.setSize({400.0, 300.0});
    view.setSceneId(scene->id());
    view.setRuntime(runtime);
    view.setSelectionModel(&selection);
    selection.selectObjectId(PhSelectionModel::Kind::Node, layer->id(),
                             scene->id());
    PhShapeEditLayerComponent *tool = nullptr;
    EXPECT_TRUE(waitUntil([&] {
      runtime->runTaskSync([](PhScene &) {});
      if (view.toolMode() != each.mode)
        view.setToolMode(each.mode);
      runtime->runTaskSync([&](PhScene &) {
        tool = layer->getComponent<PhShapeEditLayerComponent>();
      });
      return tool != nullptr;
    }));
    runtime->runTaskSync([&](PhScene &) {
      scene->setViewportSize(400, 300);
      scene->setViewZoom(1.0f);
      scene->setViewOffset(0.0f, 0.0f);
    });
    if (tool) {
      PhHoverProbe probe(*runtime, view, *layer);
      int lit = 0;
      size_t before = tool->highlighted();
      for (const double y : {100.0, 150.0, 180.0})
        for (double x = 84.0; x <= 316.0; x += 8.0) {
          const bool isDrawn = probe.isDrawnFor({x, y});
          const size_t now = tool->highlighted();
          EXPECT_EQ(isDrawn, now != before) << x << " " << y;
          lit += now != 0 ? 1 : 0;
          before = now;
        }
      EXPECT_GT(lit, 0) << "nothing was met";
    }
    selection.clear();
    runtime->flush();
    view.clearScene();
  }
}

TEST(PhScene2dViewHoverTest, OnlyAHandleThatLightsUpIsDrawn) {
  auto scene = std::make_shared<PhScene2d>();
  auto made = std::make_unique<PhNode2d>("Thing");
  PhNode2d *node = made.get();
  scene->rootNode()->addChild(std::move(made));
  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  PhSelectionModel selection;
  PhScene2dView view;
  view.setSize({400.0, 300.0});
  view.setSceneId(scene->id());
  view.setRuntime(runtime);
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, node->id(),
                           scene->id());
  PhHoverProbe probe(*runtime, view, *node);
  // Without a GPU, drawing leaves the scene with a view of no size.
  probe.beforeMove = [&] { scene->setViewportSize(400, 300); };
  const auto *gizmo = node->getComponent<PhTransformGizmoComponent2d>();
  ASSERT_NE(gizmo, nullptr);
  int lit = 0;
  auto before = gizmo->highlightedHandle();
  for (double x = 4.0; x < 400.0; x += 8.0) {
    const bool isDrawn = probe.isDrawnFor({x, 150.0});
    const auto now = gizmo->highlightedHandle();
    EXPECT_EQ(isDrawn, now != before) << x;
    lit += now != PhTransformGizmo2dHandle::None ? 1 : 0;
    before = now;
  }
  EXPECT_GT(lit, 0) << "no handle was met";
  EXPECT_LT(lit, 40);
  selection.clear();
  runtime->flush();
  view.clearScene();
}

INSTANTIATE_TEST_SUITE_P(RuntimeModes, PhSceneCompositeViewCropTest,
                         ::testing::Bool());
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "PhEditor.hpp"
#include "PhEditorSettings.hpp"
#include "PhMainWindow.hpp"
#include "PhUserDialog.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhDragPreviewProvider.hpp"
#include "theme/PhTheme.hpp"
#include "viewport/PhSharedFrameSurface.hpp"
#include "window/PhWindowBackdrop.hpp"

#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhLog.hpp>
#include <PhPeripheralServer.hpp>
#include <PhPreviewServer.hpp>
#include <PhRfidServer.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhSensorServer.hpp>
#include <PhSerialServer.hpp>
#include <PhSettingsServer.hpp>
#include <QUrl>

#include <QAction>
#include <QApplication>
#include <QColorDialog>
#include <QCursor>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QJSEngine>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>
#include <QWidget>

#ifdef Q_OS_WIN
// QWindowsApplication (window activation behaviour) is Qt GUI private API.
#include <QtGui/private/qguiapplication_p.h>
#endif

namespace {

// Some platforms do not replay an outside press after dismissing a popup.
// Forward that press to the widget below this menu so a QML field can be
// focused with the same click that closes the dropdown.
class PhChoiceMenu : public QMenu {
public:
  PhChoiceMenu(QQuickWidget *quickHost, QWidget *parent)
      : QMenu(parent), _quickHost(quickHost) {
    if (QWindow *window =
            quickHost ? quickHost->window()->windowHandle() : nullptr)
      window->installEventFilter(this);
  }

  ~PhChoiceMenu() override {
    if (QWindow *window =
            _quickHost ? _quickHost->window()->windowHandle() : nullptr)
      window->removeEventFilter(this);
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (isVisible() && event->type() == QEvent::MouseButtonPress) {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      const bool outsideMenu =
          !QRect(mapToGlobal(QPoint()), size())
               .contains(mouse->globalPosition().toPoint());
      if (outsideMenu) {
        replayAfterClose(mouse);
        return true;
      }
    }
    return QMenu::eventFilter(watched, event);
  }

  void mousePressEvent(QMouseEvent *event) override {
    const bool outsideMenu = !rect().contains(event->position().toPoint());
    const bool insideQuickHost =
        _quickHost &&
        QRect(_quickHost->mapToGlobal(QPoint()), _quickHost->size())
            .contains(event->globalPosition().toPoint());
    if (!outsideMenu || !insideQuickHost) {
      QMenu::mousePressEvent(event);
      return;
    }

    replayAfterClose(event);
  }

private:
  void replayAfterClose(const QMouseEvent *event) {
    const QPointer<QQuickWidget> quickHost = _quickHost;
    const QPointF globalPosition = event->globalPosition();
    const Qt::MouseButton button = event->button();
    const Qt::MouseButtons buttons = event->buttons();
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const Qt::MouseEventSource source = event->source();
    const QPointingDevice *device = event->pointingDevice();
    const ulong timestamp = event->timestamp();
    setAttribute(Qt::WA_NoMouseReplay);
    close();
    QMetaObject::invokeMethod(
        qApp,
        [quickHost, globalPosition, button, buttons, modifiers, source, device,
         timestamp] {
          if (!quickHost || !quickHost->isVisible() || !quickHost->isEnabled())
            return;
          QWindow *window = quickHost->window()->windowHandle();
          if (!window)
            return;
          const QPointF windowPosition = window->mapFromGlobal(globalPosition);
          auto *replay = new QMouseEvent(
              QEvent::MouseButtonPress, windowPosition, windowPosition,
              globalPosition, button, buttons, modifiers, source, device);
          replay->setTimestamp(timestamp);
          QCoreApplication::postEvent(window, replay);
        },
        Qt::QueuedConnection);
  }
  QPointer<QQuickWidget> _quickHost;
};

// QColorDialog::getColor() runs a modal nested event loop, so the first click
// on a field behind it only dismisses the dialog. Keep the picker non-modal and
// dismiss it from the application filter without consuming that press; the
// original event then continues to the clicked QML field.
class PhColorDialog : public QColorDialog {
public:
  PhColorDialog(const QColor &initial, QWidget *parent)
      : QColorDialog(initial, parent) {
    setWindowModality(Qt::NonModal);
    setAttribute(Qt::WA_DeleteOnClose);
    setOption(QColorDialog::ShowAlphaChannel);
    qApp->installEventFilter(this);
  }

  ~PhColorDialog() override { qApp->removeEventFilter(this); }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (isVisible() && event->type() == QEvent::MouseButtonPress) {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      const QRect dialogRect(mapToGlobal(QPoint()), size());
      if (!dialogRect.contains(mouse->globalPosition().toPoint()))
        reject();
    }
    return QColorDialog::eventFilter(watched, event);
  }
};

} // namespace

PhEditor &PhEditor::getInstance() {
  static PhEditor editor;
  return editor;
}

PhEditor::~PhEditor() { finalize(); }

void PhEditor::configureQtQuickGraphicsApi() {
#if defined(Q_OS_MACOS)
  QQuickWindow::setGraphicsApi(QSGRendererInterface::MetalRhi);
#elif defined(Q_OS_WIN)
  QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D12);
#elif defined(Q_OS_LINUX)
  const QString sessionType = qEnvironmentVariable("XDG_SESSION_TYPE");
  const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
  const bool isWayland =
      sessionType.compare("wayland", Qt::CaseInsensitive) == 0;
  const bool isKde = desktop.contains("KDE", Qt::CaseInsensitive) ||
                     desktop.contains("Plasma", Qt::CaseInsensitive) ||
                     qEnvironmentVariableIsSet("KDE_FULL_SESSION");
  if (!isWayland || isKde) {
    QQuickWindow::setGraphicsApi(QSGRendererInterface::VulkanRhi);
  } else {
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGLRhi);
  }
#else
  QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGLRhi);
#endif
}

void PhEditor::configureQtQuickControlsStyle() {
  // PhantomStyle is our own style: plain QtQuick.Controls types then pick up
  // the theme without every call site overriding contentItem/background.
  //
  // A style name resolves to the QML module of the same name (casing must
  // match), so this picks up the bundled PhantomStyle module — see
  // editor/styles/PhantomStyle/qmldir. That qmldir imports Basic for the
  // controls it does not define; setFallbackStyle additionally covers the case
  // where the module itself fails to load. Basic is the only style guaranteed
  // to ship with every Qt build: the platform styles are optional modules, and
  // FluentWinUI3 is missing from several distro packages (e.g. on Raspberry
  // Pi), which is why it is no longer used. An explicit QT_QUICK_CONTROLS_STYLE
  // still wins, for comparing against a stock style.
  //
  // Must run before the first QML engine exists.
  QQuickStyle::setFallbackStyle(QStringLiteral("Basic"));
  if (!qEnvironmentVariableIsSet("QT_QUICK_CONTROLS_STYLE"))
    QQuickStyle::setStyle(QStringLiteral("PhantomStyle"));
}

bool PhEditor::setTheme(const QString &id) {
  if (!_theme)
    return false;
  const bool ok = _theme->load(id);
  // Widget-side chrome doesn't observe changed(); re-apply it here. QML
  // rebinds on its own, PhMainWindow listens for the dock stylesheet.
  _theme->applyToApplication();
  return ok;
}

bool PhEditor::initialize() {
  if (_initialized)
    return true;

  // Before the main window: the palette and style it is built against must be
  // in place, or the first paint shows platform defaults.
  _theme = std::make_unique<PhTheme>();
  // The user's chosen theme, already loaded by the settings server (User scope
  // needs no project). $PH_THEME overrides it for one run.
  QString themeId = QStringLiteral("dark");
  if (const auto *settings = PhSettingsServer::section<PhEditorSettings>();
      settings && !settings->theme.empty())
    themeId = QString::fromStdString(settings->theme);
  _theme->load(qEnvironmentVariable("PH_THEME", themeId));
  _theme->applyToApplication();
  phInstallWindowBackdrop();
  // Also reachable as a singleton (`import Phantom; Theme.color.x`). The panels
  // use the `theme` context property, but Qt Quick Controls style files are
  // instantiated outside any panel's context and can only get at it this way.
  // Registered before the first engine exists, i.e. before the main window.
  //
  // Callback form, not qmlRegisterSingletonInstance: an *instance* singleton
  // may only be accessed from one engine, and the editor has several (the
  // shared panel engine, a private one per graph panel, one per QML dialog).
  // The second engine to touch it would get null and every `Theme.x` read in
  // the style would resolve to undefined. The callback runs once per engine
  // and hands out the same object; CppOwnership keeps any of them from
  // deleting it.
  qmlRegisterSingletonType<PhTheme>(
      "Phantom", 1, 0, "Theme", [](QQmlEngine *, QJSEngine *) -> QObject * {
        auto *theme = PhEditor::getInstance().theme();
        QJSEngine::setObjectOwnership(theme, QJSEngine::CppOwnership);
        return theme;
      });

  // On the engine's GPU, so that a scene view can be handed its pictures as
  // textures instead of pixels. The engine has its device by now, and Qt
  // Quick makes its own with the first window.
  PhSharedFrameSurface::useEngineAdapter();

  _mainWindow = std::make_unique<PhMainWindow>();
  setHost(_mainWindow.get());

  _engineUpdateTimer = std::make_unique<QTimer>();
  _engineUpdateTimer->setTimerType(Qt::PreciseTimer);
  QObject::connect(_engineUpdateTimer.get(), &QTimer::timeout, this, [] {
    PhEngine::getInstance().update(PhEventPollMode::InputDevicesOnly);
  });
  _engineUpdateTimer->start(1);

  _initialized = true;
  return true;
}

void PhEditor::finalize() {
  if (!_initialized && !_mainWindow && !_engineUpdateTimer)
    return;

  if (_engineUpdateTimer) {
    _engineUpdateTimer->stop();
    _engineUpdateTimer.reset();
  }

  setHost(nullptr);
  _mainWindow.reset();
  _theme.reset();
  _initialized = false;
}

void PhEditor::show() {
  if (!_initialized)
    initialize();
  // Maximised, or into the tray, as the launch says (showAtLaunch).
  if (_mainWindow)
    _mainWindow->showAtLaunch();
}

// ── Drag & drop ─────────────────────────────────────────────────────────────
QString PhEditor::dragKey() const {
  return QStringLiteral("application/x-phantom-dragitem");
}

QString PhEditor::makeAssetDrag(const QString &filePath,
                                const QString &typeName) const {
  const PhDragItem item = PhDragItem::asset(filePath, typeName);
  return PhDragItem::describe(std::span(&item, 1));
}

QString PhEditor::makeObjectDrag(const QString &objectId,
                                 const QString &typeName,
                                 const QString &sceneId,
                                 const QString &label) const {
  PhDragItem item;
  item.kind = PhDragItem::Kind::Object;
  item.typeName = typeName;
  item.objectId = objectId;
  item.sceneId = sceneId;
  item.label = label;
  return PhDragItem::describe(std::span(&item, 1));
}

void PhEditor::beginDrag(const QString &descriptor) {
  if (_activeDrag == descriptor)
    return;
  _activeDrag = descriptor;
  emit activeDragChanged();
}

void PhEditor::endDrag() { beginDrag({}); }

QString PhEditor::dragPreview(const QVariantMap &spec) const {
  return PhDragPreviewProvider::urlFor(spec);
}

bool PhEditor::canDropOnSlot(const QString &descriptor,
                             const QString &refTypeName) const {
  const PhDragItem item = PhDragItem::parse(descriptor);
  if (!item.isValid())
    return false;
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return false;
  PhDropSlot slot;
  slot.acceptedTypeName = refTypeName.toStdString();
  return drops->canAccept(PhDropTarget::PropertySlot, item.toPayload(), slot);
}

QString PhEditor::objectChoiceForDrop(const QString &dragged,
                                      const QStringList &choices) const {
  // A drag descriptor names the object outright; an outliner item key is
  // "<scene>:<kind>:<id>", and an id has no colon in it.
  QString objectId;
  const PhDragItem item = PhDragItem::parse(dragged);
  if (item.isValid() && item.kind == PhDragItem::Kind::Object)
    objectId = item.objectId;
  else if (!dragged.startsWith('{'))
    objectId = dragged.mid(dragged.lastIndexOf(':') + 1);
  if (objectId.isEmpty())
    return {};
  if (choices.contains(objectId))
    return objectId;

  // Not a choice itself: perhaps the node one of them sits on. Read from the
  // snapshots the scenes publish, as everything here that looks at a scene.
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return {};
  const std::string id = objectId.toStdString();
  for (const auto &info : scenes->getSceneInfos()) {
    const auto runtime = scenes->getRuntimeForSceneId(info.id);
    const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
    if (!directory || !directory->findObject(id))
      continue;
    for (const auto &entry : directory->objects)
      if (entry.parentId == id &&
          choices.contains(QString::fromStdString(entry.id)))
        return QString::fromStdString(entry.id);
    return {};
  }
  return {};
}

QString PhEditor::thumbnailForResource(const QString &resourceId,
                                       int size) const {
  if (resourceId.isEmpty())
    return {};
  auto &engine = PhEngine::getInstance();
  auto *as = engine.getSubsystem<PhAssetServer>();
  auto *ts = engine.getSubsystem<PhPreviewServer>();
  if (!as || !ts)
    return {};

  // A "<owner>#<sub>" id is a container subresource; the owner asset backs the
  // source file and drives cache freshness. A plain id is an asset itself.
  const std::string id = resourceId.toStdString();
  const PhAsset *owner = as->getById(PhSubAsset::ownerOf(id));
  if (!owner)
    return {};

  PhAsset asset = *owner;
  if (PhSubAsset::isSubAsset(id)) {
    asset.id = id;          // synthetic sub-asset id
    asset.typeName.clear(); // dispatched on sub-asset identity, not type
  }
  if (!ts->supports(asset))
    return {};

  std::string path = ts->cachedPath(asset, size);
  if (path.empty())
    path = ts->requestThumbnail(asset, size); // cached or kicks off generation
  if (path.empty())
    return {};
  return QUrl::fromLocalFile(QString::fromStdString(path)).toString() + "?v=" +
         QString::number(QFileInfo(QString::fromStdString(path))
                             .lastModified()
                             .toMSecsSinceEpoch());
}

QWidget *PhEditor::hostWidget() const {
  return _host ? _host->hostWindow() : nullptr;
}

void PhEditor::revealResource(const QString &resourceId) {
  if (resourceId.isEmpty())
    return;
  if (!_host) {
    PH_LOG_WARN("Cannot show an asset: no editor window is attached");
    return;
  }
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!assets)
    return;

  // Resources that came from an asset have a path; anything built at runtime
  // has nowhere to go. Said out loud rather than ignored -- a button that does
  // nothing and explains nothing is worse than no button.
  const std::string path = assets->pathForId(resourceId.toStdString());
  if (path.empty() && revealSceneObject(resourceId))
    return;
  if (path.empty()) {
    PH_LOG_WARN("Cannot show '{}': it is not backed by an asset file",
                resourceId.toStdString());
    return;
  }
  _host->revealAsset(QString::fromStdString(path));
}

// An object reference points into a scene rather than at an asset: show the
// node, or the node a component is on, the way the outliner would.
bool PhEditor::revealSceneObject(const QString &objectId) {
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes || !_host)
    return false;
  const std::string id = objectId.toStdString();
  for (const auto &info : scenes->getSceneInfos()) {
    const auto runtime = scenes->getRuntimeForSceneId(info.id);
    const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
    const auto *entry = directory ? directory->findObject(id) : nullptr;
    if (!entry)
      continue;
    const bool component =
        entry->objectKind == PhSceneObjectKind::Component3d ||
        entry->objectKind == PhSceneObjectKind::Component2d;
    const auto *node =
        component ? directory->findObject(entry->parentId) : entry;
    if (!node)
      return false;
    if (node->objectKind != PhSceneObjectKind::Node3d &&
        node->objectKind != PhSceneObjectKind::Node2d)
      return false;
    _host->revealSceneNode(QString::fromStdString(node->id),
                           QString::fromStdString(info.id),
                           node->objectKind == PhSceneObjectKind::Node3d);
    return true;
  }
  return false;
}

void PhEditor::setHost(PhEditorHost *host) {
  _host = host;
  if (!_host)
    return;
  for (const auto &desc : _pendingPanels)
    _host->realizePanel(desc);
  _pendingPanels.clear();
}

void PhEditor::registerPanel(const PhPanelDescriptor &desc) {
  if (_host)
    _host->realizePanel(desc);
  else
    _pendingPanels.push_back(desc);
}

QVariantMap PhEditor::openDialog(const QString &qmlUrl, const QString &title,
                                 const QVariantMap &props) {
  return PhUserDialog::open(hostWidget(), qmlUrl, title, props);
}

QVariantMap
PhEditor::openDialog(const QString &qmlUrl, const QString &title,
                     const QVariantMap &props,
                     const QList<QPair<QString, QObject *>> &objectProps) {
  return PhUserDialog::open(hostWidget(), qmlUrl, title, props, objectProps);
}

QString PhEditor::promptText(const QString &title, const QString &label,
                             const QString &initial) {
  const QVariantMap r =
      openDialog("qrc:/src/common/dialogs/NameInputForm.qml", title,
                 {{"label", label}, {"initialText", initial}});
  return r.value("name").toString();
}

bool PhEditor::confirm(const QString &title, const QString &message) {
  return QMessageBox::question(hostWidget(), title, message) ==
         QMessageBox::Yes;
}

void PhEditor::warn(const QString &title, const QString &message) {
  QMessageBox::warning(hostWidget(), title, message);
}

QStringList PhEditor::openFiles(const QString &title, const QString &filter) {
  return QFileDialog::getOpenFileNames(hostWidget(), title, QString(), filter);
}

int PhEditor::execDialog(QDialog &dialog) {
  // Unparented, the dialog is a top-level of its own that other windows can
  // cover. Reparenting resets the window flags, so they are carried over.
  if (!dialog.parentWidget())
    dialog.setParent(hostWidget(), dialog.windowFlags());

#ifdef Q_OS_WIN
  // Windows refuses to hand the foreground to an inactive application; Qt can
  // force it (by attaching to the foreground thread's input), but only when
  // asked to. Asked for this dialog alone so nothing else starts stealing focus.
  using QNativeInterface::Private::QWindowsApplication;
  auto *windowsApp = qGuiApp->nativeInterface<QWindowsApplication>();
  const auto previousBehavior = windowsApp
                                    ? windowsApp->windowActivationBehavior()
                                    : QWindowsApplication::DefaultActivateWindow;
  if (windowsApp)
    windowsApp->setWindowActivationBehavior(
        QWindowsApplication::AlwaysActivateWindow);
#endif

  // Queued so it runs inside exec(), once the dialog is shown.
  QTimer::singleShot(0, &dialog, [&dialog] {
    dialog.raise();
    dialog.activateWindow();
  });
  const int result = dialog.exec();

#ifdef Q_OS_WIN
  if (windowsApp)
    windowsApp->setWindowActivationBehavior(previousBehavior);
#endif
  return result;
}

// Existing path (file pre-selected) or its directory, falling back to home.
// `suggestName` keeps a file that does not exist yet, for a save dialog.
static QString phPickPathStart(const QString &initial, bool suggestName) {
  if (!initial.isEmpty()) {
    const QFileInfo info(QString::fromStdString(
        PhFilePath::resolveString(initial.toStdString())));
    if (info.exists())
      return info.filePath();
    // A file that is not there yet is the whole point of a save dialog: the
    // name goes in the field as a suggestion. For anything else it is a path
    // to nothing, so only the folder survives.
    if (info.dir().exists())
      return suggestName ? info.filePath() : info.dir().path();
  }
  return QDir::homePath();
}

QString PhEditor::pickPath(const QString &mode, const QString &title,
                           const QString &filter, const QString &initial) {
  const QString start = phPickPathStart(initial, mode == "save");
  if (mode == "directory")
    return QFileDialog::getExistingDirectory(hostWidget(), title, start);
  if (mode == "save")
    return QFileDialog::getSaveFileName(hostWidget(), title, start, filter);
  return QFileDialog::getOpenFileName(hostWidget(), title, start, filter);
}

void PhEditor::showColorDialog(const QColor &initial, const QJSValue &callback,
                               QQuickItem *anchor, const QString &title) {
  QQuickWidget *view = quickHostOf(anchor);
  const QPointer<QQuickItem> focusAnchor = anchor;
  auto *dialog =
      new PhColorDialog(initial, view ? view->window() : popupParent());
  dialog->setWindowTitle(title.isEmpty() ? tr("Select Color") : title);
  QObject::connect(dialog, &QColorDialog::colorSelected, dialog,
                   [callback](const QColor &color) mutable {
                     if (!callback.isCallable())
                       return;
                     callback.call(QJSValueList{
                         QJSValue(color.redF()), QJSValue(color.greenF()),
                         QJSValue(color.blueF()), QJSValue(color.alphaF())});
                   });
  QObject::connect(dialog, &QColorDialog::finished, dialog, [focusAnchor] {
    if (!focusAnchor)
      return;
    QTimer::singleShot(0, focusAnchor, [focusAnchor] {
      if (focusAnchor)
        focusAnchor->forceActiveFocus(Qt::OtherFocusReason);
    });
  });
  dialog->show();
}

QWidget *PhEditor::popupParent() const {
  // A popup is placed relative to its transient parent, not in absolute screen
  // space -- Wayland resolves the position in the parent surface's coordinates.
  // Parenting every menu to the main window therefore lands it at the wrong
  // place as soon as the interaction happened in another window (the settings
  // dialog, a floating dock). The active window is the one being interacted
  // with, so anchor to that and fall back to the main window.
  if (QWidget *active = QApplication::activeWindow())
    return active;
  return hostWidget();
}

QQuickWidget *PhEditor::quickHostOf(QQuickItem *item) {
  if (!item || !item->window())
    return nullptr;
  for (QWidget *widget : QApplication::allWidgets())
    if (auto *view = qobject_cast<QQuickWidget *>(widget))
      if (view->quickWindow() == item->window())
        return view;
  return nullptr;
}

void PhEditor::showChoiceMenu(const QStringList &options, int currentIndex,
                              const QJSValue &callback, QQuickItem *anchor) {
  auto invoke = [callback](int index) mutable {
    if (callback.isCallable())
      callback.call(QJSValueList{QJSValue(index)});
  };
  if (options.isEmpty()) {
    invoke(-1);
    return;
  }

  // Where the menu belongs: to the anchor field's own window when there is one,
  // so the compositor resolves its position against the surface the field is
  // actually on. Owned by that window, so it is cleaned up on shutdown; deleted
  // on close otherwise.
  QQuickWidget *view = quickHostOf(anchor);
  auto *menu = new PhChoiceMenu(view, view ? view->window() : popupParent());
  for (int i = 0; i < options.size(); ++i) {
    QAction *act = menu->addAction(options.at(i));
    act->setData(i);
    // Mark the current item in bold (a checkbox reads as a toggle, not a pick).
    if (i == currentIndex) {
      QFont font = act->font();
      font.setBold(true);
      act->setFont(font);
    }
  }

  auto chosen = std::make_shared<int>(-1);
  QObject::connect(menu, &QMenu::triggered, menu,
                   [chosen](QAction *act) { *chosen = act->data().toInt(); });
  // popup() returns immediately (no nested event loop). Deliver the result on a
  // later event-loop turn so it never runs inside the field's click handler /
  // the menu's own teardown, which is what crashed when the field got rebuilt.
  // `aboutToHide` can fire before `triggered`, so read *chosen inside the
  // queued lambda (after both have run) rather than capturing it here as still
  // -1.
  QObject::connect(menu, &QMenu::aboutToHide, this,
                   [this, menu, chosen, invoke]() mutable {
                     QMetaObject::invokeMethod(
                         this, [invoke, chosen]() mutable { invoke(*chosen); },
                         Qt::QueuedConnection);
                     menu->deleteLater();
                   });

  // A dropdown drops out of its field: flush under it, at its width. Only a
  // menu with no field to belong to follows the cursor.
  if (view && anchor) {
    const QPointF bottomLeft = anchor->mapToScene(QPointF(0, anchor->height()));
    menu->setMinimumWidth(static_cast<int>(anchor->width()));
    menu->popup(view->mapToGlobal(bottomLeft.toPoint()));
  } else {
    menu->popup(QCursor::pos());
  }
}

QStringList PhEditor::listSerialPorts() const {
  QStringList ports;
  for (const std::string &path : PhSerialServer::listPorts())
    ports << QString::fromStdString(path);
  return ports;
}

QVariantList PhEditor::listPeripheralDevices() const {
  QVariantList devices;
  auto *ps = PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!ps)
    return devices;
  for (const PhPeripheralDeviceInfo &device : ps->listDevices()) {
    QVariantMap entry;
    entry["label"] = QString::fromStdString(device.name);
    entry["id"] = QString::fromStdString(device.id);
    devices << entry;
  }
  return devices;
}

QVariantList PhEditor::listGpioPins(const QString &deviceId) const {
  QVariantList pins;
  auto *ps = PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!ps)
    return pins;
  // Resolve first, so an unnamed device offers the pins of the only header
  // there is -- the same answer the node will act on when it starts.
  const std::string resolved = ps->resolveDevice(deviceId.toStdString());
  for (const PhPinInfo &pin : ps->getDevice(resolved).pins) {
    QVariantMap entry;
    entry["label"] = QString::fromStdString(pin.label);
    entry["number"] = pin.number;
    pins << entry;
  }
  return pins;
}

QVariantList PhEditor::listRfidReaders() const {
  QVariantList readers;
  auto *rs = PhEngine::getInstance().getSubsystem<PhRfidServer>();
  if (!rs)
    return readers;
  for (const PhRfidReaderInfo &reader : rs->listReaders()) {
    QVariantMap entry;
    entry["label"] = QString::fromStdString(reader.name);
    entry["id"] = QString::fromStdString(reader.id);
    readers << entry;
  }
  return readers;
}

QVariantList PhEditor::listSensorDevices() const {
  QVariantList devices;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSensorServer>();
  if (!ss)
    return devices;
  for (const PhSensorDeviceInfo &device : ss->listDevices()) {
    QVariantMap entry;
    entry["label"] = QString::fromStdString(device.name);
    entry["id"] = QString::fromStdString(device.id);
    devices << entry;
  }
  return devices;
}

QVariantList PhEditor::listAudioDevices(bool capture) const {
  QVariantList devices;
  auto *as = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!as)
    return devices;
  for (const PhAudioDeviceInfo &device : as->getDevices(
           capture ? PhAudioDirection::Capture : PhAudioDirection::Playback)) {
    QVariantMap entry;
    entry["label"] = QString::fromStdString(device.name);
    entry["id"] = QString::fromStdString(device.id);
    entry["channels"] = device.channels;
    entry["isDefault"] = device.isDefault;
    entry["host"] = QString::fromStdString(device.host);
    devices << entry;
  }
  return devices;
}

QStringList PhEditor::listAudioBuses() const {
  QStringList buses;
  auto *as = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!as)
    return buses;
  const std::vector<std::string> names = as->getBusNames();
  // The first one is the master mix.
  for (size_t i = 1; i < names.size(); ++i)
    buses << QString::fromStdString(names[i]);
  return buses;
}

void PhEditor::setOverrideCursor(int shape) {
  QGuiApplication::setOverrideCursor(
      QCursor(static_cast<Qt::CursorShape>(shape)));
}

void PhEditor::restoreOverrideCursor() {
  QGuiApplication::restoreOverrideCursor();
}

void PhEditor::showEditMenu(QObject *field) {
  if (!field)
    return;

  const bool hasSelection =
      !field->property("selectedText").toString().isEmpty();
  const bool readOnly = field->property("readOnly").toBool();
  const bool canPaste = field->property("canPaste").toBool();

  // Non-blocking popup (not exec()) for the same reason as showChoiceMenu: a
  // nested event loop here could rebuild and delete the invoking field mid-
  // handler. Action handlers use `field` as the connection context, so they are
  // dropped automatically if the field is gone by the time one fires.
  auto *menu = new QMenu(popupParent());

  QAction *cut = menu->addAction(tr("Cut"));
  cut->setEnabled(hasSelection && !readOnly);
  connect(cut, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "cut"); });

  QAction *copy = menu->addAction(tr("Copy"));
  copy->setEnabled(hasSelection);
  connect(copy, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "copy"); });

  QAction *paste = menu->addAction(tr("Paste"));
  paste->setEnabled(canPaste && !readOnly);
  connect(paste, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "paste"); });

  menu->addSeparator();
  QAction *selectAll = menu->addAction(tr("Select All"));
  connect(selectAll, &QAction::triggered, field,
          [field] { QMetaObject::invokeMethod(field, "selectAll"); });

  connect(menu, &QMenu::aboutToHide, menu, [menu] { menu->deleteLater(); });
  menu->popup(QCursor::pos());
}

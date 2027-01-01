#pragma once

// Complete type, not a forward declaration: the `theme` Q_PROPERTY below is a
// QObject pointer, which moc can only register for a fully-defined type.
#include "common/PhEngineBridge.hpp"
#include "settings/PhTagColors.hpp"
#include "theme/PhTheme.hpp"

#include <QColor>
#include <QJSValue>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <memory>
#include <vector>

class PhEngine;
class PhInputForwarder;
class PhRhiSlotFlip;
class PhMainWindow;
class QDialog;
class QQuickItem;
class QQuickWidget;
class QTimer;
class QWidget;

// A dockable view contributed to the editor (e.g. by a plugin). Mirrors the
// "Qt Native + Qt Model + QML" panel convention: a QML file plus the C++
// QObjects (typically a model) exposed to it.
struct PhPanelDescriptor {
  enum class Area { Left, Right, Bottom, Center };

  QString id;
  QString title;
  QString qmlUrl;
  // Tabler icon name for the tab; empty picks one from the title.
  QString icon;
  // Published as QML context properties. Panels share one QML engine, and so
  // one root context: pick names unique across all panels (prefix them with
  // the plugin), or two panels using the same name will overwrite each other.
  QList<QPair<QString, QObject *>> contextObjects;
  Area area = Area::Right;
};

// A workbench contributed to the editor (e.g. by a plugin): one task's own
// screen, chosen from the bar down the window's left edge. QML that fills the
// window's centre, and the C++ QObjects behind it, as a panel has. It shares
// the project, the selection and undo with every other workbench.
struct PhWorkbenchDescriptor {
  QString id;
  QString title;
  QString qmlUrl;
  // Tabler icon name for the bar.
  QString icon;
  // Without a project open it cannot be chosen, and is left for Home when the
  // project closes.
  bool needsProject = true;
  // As PhPanelDescriptor::contextObjects.
  QList<QPair<QString, QObject *>> contextObjects;
};

// Implemented by the concrete editor window (PhMainWindow). Keeps PhEditor
// decoupled from the dock system and Qt widgets through this seam.
class PhEditorHost {
public:
  virtual ~PhEditorHost() = default;
  virtual QWidget *hostWindow() = 0;
  virtual void realizePanel(const PhPanelDescriptor &desc) = 0;
  virtual void realizeWorkbench(const PhWorkbenchDescriptor &desc) = 0;
  // Its content is destroyed before this returns: the code behind it may be
  // about to go.
  virtual void removePanel(const PhPanelDescriptor &desc) = 0;
  virtual void removeWorkbench(const PhWorkbenchDescriptor &desc) = 0;
  // Show an asset in the asset browser: navigate to its folder and select it.
  // The host owns that panel; this is how anything else asks.
  virtual void revealAsset(const QString &assetPath) = 0;
  // Open it where its type is edited, leaving what is selected as it is.
  virtual void openAsset(const QString &assetPath) = 0;
  // Select a scene node and bring it into view, as an outliner double-click
  // does.
  virtual void revealSceneNode(const QString &nodeId,
                               const QString &sceneId) = 0;
  // The workbenches there are, as PhEditorState::workbenches has them.
  virtual QVariantList workbenches() const { return {}; }
};

// Editor-side counterpart of PhEngine: the GUI hub, extension registry, and
// native window/dialog service. Always available; the engine never touches it.
// Exposed to QML as `editor`. Plugins contribute views through registerPanel()
// and registerWorkbench(), realized once a host window attaches.
//
// Things intrinsically tied to the host window (native dialogs, file pickers,
// window creation) live here directly. Orthogonal future services (theme,
// shortcuts, ...) should instead be owned as member services.
class PhEditorExtensions;

class PhEditor : public QObject {
  Q_OBJECT

public:
  static PhEditor &instance();

  static void configureQtQuickGraphicsApi();

  // Pins the Qt Quick Controls style before any QML engine exists. Must run
  // before QApplication so the choice is in place for the first engine.
  static void configureQtQuickControlsStyle();

  // Design tokens (colours, metrics, typography) shared by QML, the widget
  // palette and the dock chrome. Owned here so it outlives the main window and
  // is reachable from plugin panels. Never null after initialize(). The object
  // identity is stable across theme switches (only its tokens change), so QML
  // can bind through it.
  Q_PROPERTY(PhTheme *theme READ theme CONSTANT)
  PhTheme *theme() const { return _theme.get(); }
  // Loads a theme by id and re-applies it everywhere (palette, dock chrome,
  // QML bindings). No restart needed.
  Q_INVOKABLE bool setTheme(const QString &id);

  // The colours tags were given. Null before initialize().
  Q_PROPERTY(PhTagColors *tagColors READ tagColors CONSTANT)
  PhTagColors *tagColors() const { return _tagColors.get(); }

  // The engine, the way an MCP agent reaches it (see PhEngineBridge): what a
  // plugin's QML reads and edits it through. Never null.
  Q_PROPERTY(PhEngineBridge *engine READ engineBridge CONSTANT)
  PhEngineBridge *engineBridge() const;

  // The engine the editor was given: the only way editor code (and an editor
  // module of a plugin) reaches it. Not PhEngine::instance(), which only
  // the front end that wires the two together calls (PhSourceLayoutTest).
  static PhEngine &engine();
  // What initialize() does first. A test that builds editor parts without the
  // window attaches the engine it set up.
  static void attachEngine(PhEngine *engine);
  // One step of the engine, then the views look for what the scenes published
  // (engineUpdated). The editor's own loop calls it, when the engine is woken
  // or due; a test without the window calls it itself.
  void updateEngine();

  // The one place the editor is given its engine, which must be initialized
  // and outlive it.
  bool initialize(PhEngine &engine);
  void finalize();
  bool isInitialized() const { return _initialized; }
  void show();

  void setHost(PhEditorHost *host);
  PhEditorHost *host() const { return _host; }

  // Extension point: contribute a dockable view. Realized immediately if a
  // host is attached, otherwise queued until one is (e.g. a plugin loaded by
  // the engine before the main window exists).
  void registerPanel(const PhPanelDescriptor &desc);
  // Extension point: contribute a workbench, below the editor's own in the
  // bar. Realized as a panel is.
  void registerWorkbench(const PhWorkbenchDescriptor &desc);
  // Take one back, content and all. A panel's place is kept for when it is
  // registered again.
  void withdrawPanel(const PhPanelDescriptor &desc);
  void withdrawWorkbench(const PhWorkbenchDescriptor &desc);

  // What plugins add to the editor (panels, widgets, settings pages, editor
  // modules), read once after the main window is up.
  PhEditorExtensions *extensions() const { return _extensions.get(); }
  // The QML a plugin gave for a PhMeta::Widget name; empty for none. What
  // PropertyField asks before its own widgets.
  Q_INVOKABLE QString widgetUrl(const QString &name) const;

  // Native QDialog hosting a QML form (see PhUserDialog), centered on the host.
  // Returns the form's `result` map, or an empty map on cancel.
  Q_INVOKABLE QVariantMap openDialog(const QString &qmlUrl,
                                     const QString &title,
                                     const QVariantMap &props = {});
  QVariantMap openDialog(const QString &qmlUrl, const QString &title,
                         const QVariantMap &props,
                         const QList<QPair<QString, QObject *>> &objectProps);

  // Common shorthands built on the above / native dialogs.
  Q_INVOKABLE QString promptText(const QString &title, const QString &label,
                                 const QString &initial = QString());
  Q_INVOKABLE bool confirm(const QString &title, const QString &message);
  // Say why something could not be done. A refusal with no dialog reads as the
  // menu entry being broken.
  Q_INVOKABLE void warn(const QString &title, const QString &message);
  Q_INVOKABLE QStringList openFiles(const QString &title,
                                    const QString &filter = QString());
  // Runs a modal dialog on the host window and makes it the active window,
  // even when another application holds the foreground -- right after a file
  // drop from Explorer it does, and Windows would otherwise only flash the
  // taskbar, leaving the dialog behind other windows.
  int execDialog(QDialog &dialog);

  // Non-modal native color picker (with alpha). `callback(r, g, b, a)` runs
  // only when a color is accepted. `anchor` identifies the QQuickWidget that
  // should remain directly clickable while the picker is open.
  Q_INVOKABLE void showColorDialog(const QColor &initial,
                                   const QJSValue &callback, QQuickItem *anchor,
                                   const QString &title = QString());

  // Native path picker. `mode` is "open" | "save" | "directory". Starts at
  // `initial` (virtual prefixes like assets:// are resolved; falls back to the
  // home directory). Returns the chosen path, or an empty string on cancel.
  Q_INVOKABLE QString pickPath(const QString &mode, const QString &title,
                               const QString &filter = QString(),
                               const QString &initial = QString());

  // Native edit context menu (Cut/Copy/Paste/Select All) for a QML text field
  // (TextField/TextArea). Used by PhTextField to replace the built-in QML menu.
  Q_INVOKABLE void showEditMenu(QObject *field);

  // A native tooltip to the right of `anchor`; empty text takes it down. For a
  // QQuickWidget too narrow to hold a QML tip (the workbench bar), which
  // squeezes the tip into its width.
  Q_INVOKABLE void showToolTip(QQuickItem *anchor, const QString &text);

  // An application-wide cursor, for a drag that wanders off the item it began
  // on (the viewport navigation buttons). Each set is matched by one restore.
  Q_INVOKABLE void setOverrideCursor(int shape);
  Q_INVOKABLE void restoreOverrideCursor();

  // Native choice menu at the cursor (used by PhComboField — QML popups clip
  // and misposition inside QQuickWidget). Non-blocking: the menu is popped up
  // and `callback(index)` is invoked asynchronously with the chosen index (or
  // -1 if dismissed). Avoids the nested event loop of QMenu::exec(), which
  // could delete the invoking field mid-handler and abort.
  // `anchor` is the field the menu drops out of. Pass it: a dropdown belongs to
  // its field, so it opens flush under it and at its width, and it lands in the
  // right window whichever window the field lives in. Without one the menu
  // falls back to the cursor, which is what a context menu wants.
  Q_INVOKABLE void showChoiceMenu(const QStringList &options, int currentIndex,
                                  const QJSValue &callback,
                                  QQuickItem *anchor = nullptr);

  // The same menu of rows that say more: each {text, detail (at the right
  // edge), icon, iconColor, isCurrent}, or {isSeparator: true}, which counts as
  // a row too. One with `rows` of its own opens them beside it, and the
  // callback is given the one chosen there after the row's index.
  Q_INVOKABLE void showRowMenu(const QVariantList &rows,
                               const QJSValue &callback,
                               QQuickItem *anchor = nullptr);

  // Available serial device paths (for the serialPort property widget). A
  // best-effort snapshot; the port may still be unplugged when set.
  Q_INVOKABLE QStringList listSerialPorts() const;

  // Sound devices every audio backend can open (for the audioOutputDevice /
  // audioInputDevice property widgets). Each entry is { "label": "Scarlett
  // 18i20", "id": "miniaudio:...", "channels": 20, "isDefault": false,
  // "host": "PulseAudio" } -- the label is shown, the id is committed. An
  // empty id is not in the list: it means "follow the system default", and
  // the field adds that row itself.
  Q_INVOKABLE QVariantList listAudioDevices(bool capture) const;

  // The project's buses besides the master mix, by name (for the audioBus
  // property widget). The name is what a scene stores; the master mix is the
  // empty name, and the field adds that row itself.
  Q_INVOKABLE QStringList listAudioBuses() const;

  // ── Drag & drop ────────────────────────────────────────────────────────
  // A single MIME type carries a JSON descriptor of whatever is being dragged;
  // drop targets parse it and decide what to do (see PhDragItem / the engine's
  // PhDropServer). Sources build the descriptor through these helpers so
  // the shape and key live in one place. `dragKey` is the only MIME key any
  // Drag/DropArea needs.
  Q_PROPERTY(QString dragKey READ dragKey CONSTANT)
  QString dragKey() const;
  // `filePath` may carry a "#fragment" sub-asset selector; it is split out.
  // Show the asset behind a resource reference. What a reference field does
  // when it is asked where its value came from: any of them, not just a
  // script's, because "which asset is this" is the same question every time.
  // A reference to a scene object instead selects it, as the outliner would.
  // An asset may also be named by its path (assets://Show.asset).
  Q_INVOKABLE void revealResource(const QString &resourceId);
  // Open an asset file where its type is edited: the panel of whatever refers
  // to it stays, which revealing it would replace with the asset's own.
  void openAsset(const QString &assetPath);
  // Make an asset of `typeName` where the person says, then open it once the
  // caller has used it: the id to choose, empty when nothing was made. What a
  // property's "New ..." choice does (PhMeta::NewAsset).
  Q_INVOKABLE QString newAsset(const QString &typeName);
  Q_INVOKABLE QString newAssetLabel(const QString &typeName) const;
  // What a field that takes a font offers besides (PhFontChoices): those that
  // are installed by now.
  Q_INVOKABLE QVariantList systemFonts() const;
  Q_INVOKABLE QVariantMap systemFontOf(const QString &assetId) const;
  Q_INVOKABLE QString fontSample(const QString &assetId, const QString &letters,
                                 int pixels, const QColor &color) const;
  Q_INVOKABLE QString systemFontAsset(const QString &family,
                                      const QString &style);

  Q_INVOKABLE QString makeAssetDrag(const QString &filePath,
                                    const QString &typeName) const;
  Q_INVOKABLE QString makeObjectDrag(const QString &objectId,
                                     const QString &typeName,
                                     const QString &sceneId,
                                     const QString &label) const;

  // The descriptor of the editor drag under way, empty when there is none.
  // Every panel is its own QQuickWidget, and a drop target only hears of a
  // drag once the cursor is over it; this is how the others know one is on,
  // so each can say up front whether it would take it (PhDropZone.available).
  // Sources report it from Drag.onDragStarted / onDragFinished. A drag from
  // outside the editor (files from the desktop) never sets it.
  Q_PROPERTY(QString activeDrag READ activeDrag NOTIFY activeDragChanged)
  QString activeDrag() const { return _activeDrag; }
  Q_INVOKABLE void beginDrag(const QString &descriptor);
  Q_INVOKABLE void endDrag();

  // The picture that follows the cursor during a drag, as an image URL for
  // Drag.imageSource (see PhDragPreviewProvider). `spec` holds:
  //   title      what is dragged (the first of a set)
  //   count      how many are (a stack and a number when more than one)
  //   icon       a phicon name, drawn when there is no thumbnail
  //   color      the swatch behind the icon or thumbnail
  //   thumbnail  an image URL (a file:// thumbnail), optional
  // Set it before Drag.active turns on: the picture is read as the drag
  // starts and not looked at again.
  Q_INVOKABLE QString dragPreview(const QVariantMap &spec) const;

  // True when a reference slot accepting `refTypeName` would take this dragged
  // descriptor. Drop targets call it on enter so an incompatible drag is
  // visibly rejected instead of silently doing nothing. Empty refTypeName
  // accepts anything.
  Q_INVOKABLE bool canDropOnSlot(const QString &descriptor,
                                 const QString &refTypeName) const;

  // A scene object dropped on a reference field whose choices are fixed (an
  // object ref with a PhMeta::OptionsMethod): the choice it stands for, or
  // empty when it fits none. The object itself when it is one of them;
  // otherwise the one of them that is its component -- a camera field takes the
  // camera component, and the outliner drags the node it is on. `dragged` may
  // be a drag descriptor or an outliner item key; both are read for the id.
  // Choices may also be the paths of assets, for an asset dropped on them.
  Q_INVOKABLE QString objectChoiceForDrop(const QString &dragged,
                                          const QStringList &choices) const;

  // Cache-busted thumbnail URL for a referenced resource id (an asset id, or a
  // "<owner>#<sub>" container subresource id, or an asset's path). Returns the
  // cached file URL when fresh and otherwise kicks off async generation and
  // returns empty: thumbnailReady has it then. Used by reference-field chips.
  Q_INVOKABLE QString thumbnailForResource(const QString &resourceId,
                                           int size = 32) const;

  // Closes the open project and opens it again, asking about unsaved changes
  // first: what it stopped using is unloaded as it opens.
  Q_INVOKABLE void reopenProject();

signals:
  void activeDragChanged();
  // What thumbnailForResource had not yet.
  void thumbnailReady(const QString &resourceId, const QString &url);
  // An asset was saved: what was made of its file is of another one.
  void assetSaved(const QString &assetId);
  // After every updateEngine(): a scene that stepped woke it, so what it drew
  // for a view is there to take.
  void engineUpdated();
  // Whose a view is, PhEditorExtensions knows by listening while it loads a
  // plugin.
  void panelRegistered(const PhPanelDescriptor &desc);
  void workbenchRegistered(const PhWorkbenchDescriptor &desc);

private:
  PhEditor() = default;
  ~PhEditor() override;

  // revealResource for a scene object id: false when no open scene has it.
  bool revealSceneObject(const QString &objectId);

  QWidget *hostWidget() const;
  // Window a native popup should be anchored to when it has no anchor item (see
  // the definition: a popup is positioned relative to its transient parent, not
  // on the screen).
  QWidget *popupParent() const;
  // The QQuickWidget presenting a QML item. Its quick window is offscreen, so
  // this is the only way from an item to screen coordinates.
  static QQuickWidget *quickHostOf(QQuickItem *item);

  bool _initialized = false;
  std::unique_ptr<PhTheme> _theme;
  std::unique_ptr<PhTagColors> _tagColors;
  std::unique_ptr<PhMainWindow> _mainWindow;
  std::unique_ptr<QTimer> _engineUpdateTimer;
  std::unique_ptr<PhInputForwarder> _inputForwarder;
  std::unique_ptr<PhRhiSlotFlip> _rhiSlotFlip;
  PhEditorHost *_host = nullptr;
  std::vector<PhPanelDescriptor> _pendingPanels;
  std::vector<PhWorkbenchDescriptor> _pendingWorkbenches;
  mutable std::unique_ptr<PhEngineBridge> _engineBridge;
  std::unique_ptr<PhEditorExtensions> _extensions;
  QString _activeDrag;
};

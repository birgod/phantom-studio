#pragma once

#include "PhEditorApi.hpp"
#include "PhSelectionModel.hpp"
#include <PhDropServer.hpp>
#include <PhLayer.hpp>
#include <PhPropertyEditSession.hpp>
#include <PhQuaternion.hpp>
#include <PhRef.hpp>
#include <PhSceneRuntime.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

class PhNode3d;
class PhResource;
class PhScene;
class PhSceneRuntime;
class PhAssetServer;
class PhResourceServer;
class PhCommandServer;
struct PhSceneObjectDirectory;
class PhScene3dPreview;
class PhMaterial3dPreview;
class PhMediaDecoder;
class PhAudioPlayer;
class PhTextureResource;
class PhLiveTextureFeed;
class PhMediaPlayback;
class PhCommand;
class QTimer;

class PH_EDITOR_API PhPropertyModel : public QObject {
  Q_OBJECT

  // Edited through the unified header (setHeaderName/Active/Tag); exposed
  // read-only for any direct binding.
  Q_PROPERTY(QString name READ name NOTIFY nodeChanged)
  Q_PROPERTY(bool active READ active NOTIFY nodeChanged)
  Q_PROPERTY(QString tag READ tag NOTIFY nodeChanged)
  Q_PROPERTY(quintptr nodeKey READ nodeKey NOTIFY nodeChanged)
  Q_PROPERTY(qulonglong revision READ revision NOTIFY revisionChanged)

  Q_PROPERTY(float posX READ posX WRITE setPosX NOTIFY nodeChanged)
  Q_PROPERTY(float posY READ posY WRITE setPosY NOTIFY nodeChanged)
  Q_PROPERTY(float posZ READ posZ WRITE setPosZ NOTIFY nodeChanged)

  Q_PROPERTY(float scaleX READ scaleX WRITE setScaleX NOTIFY nodeChanged)
  Q_PROPERTY(float scaleY READ scaleY WRITE setScaleY NOTIFY nodeChanged)
  Q_PROPERTY(float scaleZ READ scaleZ WRITE setScaleZ NOTIFY nodeChanged)

  Q_PROPERTY(float rotX READ rotX WRITE setRotX NOTIFY nodeChanged)
  Q_PROPERTY(float rotY READ rotY WRITE setRotY NOTIFY nodeChanged)
  Q_PROPERTY(float rotZ READ rotZ WRITE setRotZ NOTIFY nodeChanged)

  Q_PROPERTY(QVariantList components READ components NOTIFY nodeChanged)
  Q_PROPERTY(QStringList componentTypes READ componentTypes CONSTANT)

  Q_PROPERTY(QVariantMap positionMeta READ positionMeta CONSTANT)
  Q_PROPERTY(QVariantMap rotationMeta READ rotationMeta CONSTANT)
  Q_PROPERTY(QVariantMap scaleMeta READ scaleMeta CONSTANT)

  Q_PROPERTY(bool hasNode READ hasNode NOTIFY nodeChanged)

  // ── 2D node properties ───────────────────────────────────────────────────
  Q_PROPERTY(bool hasLayer READ hasLayer NOTIFY node2dChanged)
  Q_PROPERTY(QString name2d READ name2d NOTIFY node2dChanged)
  Q_PROPERTY(bool active2d READ active2d NOTIFY node2dChanged)
  Q_PROPERTY(QString tag2d READ tag2d NOTIFY node2dChanged)
  Q_PROPERTY(quintptr nodeKey2d READ nodeKey2d NOTIFY node2dChanged)

  Q_PROPERTY(float posX2d READ posX2d WRITE setPosX2d NOTIFY node2dChanged)
  Q_PROPERTY(float posY2d READ posY2d WRITE setPosY2d NOTIFY node2dChanged)
  Q_PROPERTY(float rot2d READ rot2d WRITE setRot2d NOTIFY node2dChanged)
  Q_PROPERTY(
      float scaleX2d READ scaleX2d WRITE setScaleX2d NOTIFY node2dChanged)
  Q_PROPERTY(
      float scaleY2d READ scaleY2d WRITE setScaleY2d NOTIFY node2dChanged)
  Q_PROPERTY(float sizeW READ sizeW WRITE setSizeW NOTIFY node2dChanged)
  Q_PROPERTY(float sizeH READ sizeH WRITE setSizeH NOTIFY node2dChanged)
  Q_PROPERTY(float pivotX READ pivotX WRITE setPivotX NOTIFY node2dChanged)
  Q_PROPERTY(float pivotY READ pivotY WRITE setPivotY NOTIFY node2dChanged)
  Q_PROPERTY(
      float opacity2d READ opacity2d WRITE setOpacity2d NOTIFY node2dChanged)

  Q_PROPERTY(QVariantList components2d READ components2d NOTIFY node2dChanged)
  Q_PROPERTY(QStringList componentTypes2d READ componentTypes2d CONSTANT)

  Q_PROPERTY(bool hasResource READ hasResource NOTIFY resourceChanged)
  Q_PROPERTY(QString resourceName READ resourceName NOTIFY resourceChanged)
  Q_PROPERTY(
      QString resourceTypeName READ resourceTypeName NOTIFY resourceChanged)
  Q_PROPERTY(QVariantList resourceProperties READ resourceProperties NOTIFY
                 resourceChanged)
  Q_PROPERTY(quintptr resourceKey READ resourceKey NOTIFY resourceChanged)
  Q_PROPERTY(
      QVariantList resourceActions READ resourceActions NOTIFY resourceChanged)
  Q_PROPERTY(
      bool hasScriptResource READ hasScriptResource NOTIFY resourceChanged)
  Q_PROPERTY(QString scriptRunStatus READ scriptRunStatus NOTIFY
                 scriptRunResultChanged)
  Q_PROPERTY(QString scriptRunOutput READ scriptRunOutput NOTIFY
                 scriptRunResultChanged)
  Q_PROPERTY(
      QString scriptRunValue READ scriptRunValue NOTIFY scriptRunResultChanged)
  Q_PROPERTY(
      QString scriptRunError READ scriptRunError NOTIFY scriptRunResultChanged)

  // ── Generic object (e.g. a selected graph node) ──────────────────────────
  Q_PROPERTY(bool hasObject READ hasObject NOTIFY objectChanged)
  Q_PROPERTY(QString objectName READ objectName NOTIFY objectChanged)
  Q_PROPERTY(QString objectRawName READ objectRawName NOTIFY objectChanged)
  Q_PROPERTY(QString objectTypeName READ objectTypeName NOTIFY objectChanged)
  Q_PROPERTY(
      QVariantList objectProperties READ objectProperties NOTIFY objectChanged)
  Q_PROPERTY(QString objectError READ objectError NOTIFY objectChanged)
  // Bumped on every object snapshot refresh. Drives the imperative value
  // re-sync of the object's property rows (the way `revision` does for 3D
  // nodes), so an external edit — e.g. from the graph canvas — updates the
  // displayed value even when the field's delegate is reused.
  Q_PROPERTY(qulonglong objectRevision READ objectRevision NOTIFY objectChanged)
  // Graph-node ports (empty for non-graph objects): name/dataType/id rows
  // shown read-only above the editable properties.
  Q_PROPERTY(QVariantList objectInputs READ objectInputs NOTIFY objectChanged)
  Q_PROPERTY(QVariantList objectOutputs READ objectOutputs NOTIFY objectChanged)
  // Live dataflow values keyed by port id, refreshed each update while a graph
  // node is selected (the panel rebinds the value column without a full
  // objectChanged rebuild, mirroring the graph canvas).
  Q_PROPERTY(QVariantMap objectPortValues READ objectPortValues NOTIFY
                 objectPortValuesChanged)

  Q_PROPERTY(bool hasScene READ hasScene NOTIFY sceneChanged)
  Q_PROPERTY(QString sceneName READ sceneName NOTIFY sceneChanged)
  Q_PROPERTY(
      QVariantList sceneProperties READ sceneProperties NOTIFY sceneChanged)
  Q_PROPERTY(bool sceneRunning READ sceneRunning NOTIFY sceneChanged)
  Q_PROPERTY(bool scenePaused READ scenePaused NOTIFY sceneChanged)

  // ── Unified identity header ──────────────────────────────────────────────
  // One header surface over every selection kind (3D/2D node, graph object,
  // resource, scene). headerChanged fans in from all per-kind signals so the
  // QML rebinds whatever is selected.
  Q_PROPERTY(bool hasHeader READ hasHeader NOTIFY headerChanged)
  // How many objects the shared selection holds while the panel shows its
  // active one; 0 when it shows something else (an asset).
  Q_PROPERTY(
      int selectionCount READ selectionCount NOTIFY selectionCountChanged)
  // Over a multi-selection: the transform channels whose value differs among
  // the selected objects ("posX", "rotY", "sizeW", ...: true), and how many of
  // the panel's components are left out for not being on every one of them.
  // Reflected rows say the same with their own "mixed".
  Q_PROPERTY(QVariantMap mixed READ mixed NOTIFY mixedChanged)
  Q_PROPERTY(
      int hiddenComponentCount READ hiddenComponentCount NOTIFY mixedChanged)
  Q_PROPERTY(QString headerIcon READ headerIcon NOTIFY headerChanged)
  Q_PROPERTY(QString headerColor READ headerColor NOTIFY headerChanged)
  Q_PROPERTY(QString headerSceneName READ headerSceneName NOTIFY headerChanged)
  Q_PROPERTY(QString headerTypeName READ headerTypeName NOTIFY headerChanged)
  Q_PROPERTY(QString headerName READ headerName WRITE setHeaderName NOTIFY
                 headerChanged)
  Q_PROPERTY(
      bool headerNameEditable READ headerNameEditable NOTIFY headerChanged)
  Q_PROPERTY(bool headerHasActive READ headerHasActive NOTIFY headerChanged)
  Q_PROPERTY(bool headerActive READ headerActive WRITE setHeaderActive NOTIFY
                 headerChanged)
  Q_PROPERTY(bool headerLocked READ headerLocked WRITE setHeaderLocked NOTIFY
                 headerChanged)
  Q_PROPERTY(bool headerHasLock READ headerHasLock NOTIFY headerChanged)
  // A node's transform lock (PhNode3d::isTransformLocked): the Transform
  // card's own switch.
  Q_PROPERTY(bool headerTransformLocked READ headerTransformLocked WRITE
                 setHeaderTransformLocked NOTIFY headerChanged)
  Q_PROPERTY(
      bool headerLockInherited READ headerLockInherited NOTIFY headerChanged)
  Q_PROPERTY(bool headerHasTag READ headerHasTag NOTIFY headerChanged)
  Q_PROPERTY(
      QString headerTag READ headerTag WRITE setHeaderTag NOTIFY headerChanged)
  Q_PROPERTY(
      bool headerHasAssetPath READ headerHasAssetPath NOTIFY headerChanged)
  Q_PROPERTY(QString headerAssetPath READ headerAssetPath NOTIFY headerChanged)

  // ── Preview footer (asset-backed resources) ──────────────────────────────
  // kind selects the preview component ("image"/"video"/"font"/"audio"),
  // source is a cache-busted URL (empty while generating or for non-previewable
  // selections), info is the "file — size" caption.
  Q_PROPERTY(QString previewKind READ previewKind NOTIFY previewChanged)
  Q_PROPERTY(QString previewSource READ previewSource NOTIFY previewChanged)
  Q_PROPERTY(QString previewInfo READ previewInfo NOTIFY previewChanged)
  // A "texture" preview drawn by the engine straight into textures of the
  // panel's own (PhLiveTextureFeed), for a PhLiveTexture to show. While its
  // `sharing` is false, previewSource carries the pixels instead.
  Q_PROPERTY(QObject *previewTextureFeed READ previewTextureFeed CONSTANT)
  Q_PROPERTY(bool previewExpanded READ previewExpanded WRITE setPreviewExpanded
                 NOTIFY previewExpandedChanged)
  // What a "material" preview is shown on (PhMaterialPreviewShape by name),
  // kept for this user. The shapes are [{name, icon}].
  Q_PROPERTY(QString previewShape READ previewShape WRITE setPreviewShape NOTIFY
                 previewShapeChanged)
  Q_PROPERTY(QVariantList previewShapes READ previewShapes CONSTANT)
  // Where the label column was dragged (PhLabelColumn::chosenRatio), kept
  // for this user across sessions. Negative: fit the labels.
  Q_PROPERTY(double labelRatio READ labelRatio WRITE setLabelRatio NOTIFY
                 labelRatioChanged)
  // The cards folded shut, by what they show: a component's reflected type
  // name, or "Transform". One answer for every object -- folding a Mesh
  // Renderer folds them all, as in Unity -- kept for this user.
  Q_PROPERTY(QStringList collapsedCards READ collapsedCards NOTIFY
                 collapsedCardsChanged)
  // Media transport (video / audio). Position and duration are in seconds;
  // playbackChanged fires often (per frame / per tick) without a full preview
  // rebuild so the seek bar animates smoothly.
  Q_PROPERTY(
      bool videoPreviewPlaying READ videoPreviewPlaying NOTIFY playbackChanged)
  Q_PROPERTY(double previewPosition READ previewPosition NOTIFY playbackChanged)
  Q_PROPERTY(double previewDuration READ previewDuration NOTIFY previewChanged)
  Q_PROPERTY(
      bool audioPreviewPlaying READ audioPreviewPlaying NOTIFY playbackChanged)

public:
  explicit PhPropertyModel(QObject *parent = nullptr);
  ~PhPropertyModel() override;

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);
  void setCommandServer(PhCommandServer *cs);

  void setNodeId(const std::string &sceneId, const std::string &nodeId);
  quintptr nodeKey() const;
  qulonglong revision() const { return _revision; }
  bool hasNode() const { return !_nodeId.empty(); }

  void setLayerId(const std::string &sceneId, const std::string &nodeId);
  bool hasLayer() const { return !_node2dId.empty(); }
  quintptr nodeKey2d() const;

  void setSelection(const PhSelectionModel::Selection &selection);

  void setResource(std::shared_ptr<PhResource> resource);
  bool hasResource() const { return _resource != nullptr; }
  QString resourceName() const;
  QString resourceTypeName() const;
  QVariantList resourceProperties() const;
  // The verbs the resource's type declares (PhMeta::AssetAction) that always
  // apply and take nothing: { method, label }. The asset browser's menu has the
  // rest.
  QVariantList resourceActions() const;
  Q_INVOKABLE void runResourceAction(const QString &method);
  quintptr resourceKey() const;
  bool hasScriptResource() const;
  QString scriptRunStatus() const { return _scriptRunStatus; }
  QString scriptRunOutput() const { return _scriptRunOutput; }
  QString scriptRunValue() const { return _scriptRunValue; }
  QString scriptRunError() const { return _scriptRunError; }

  // Generic object inspector: shows a reflected object's own properties (used
  // for graph node selection). Coexists with the scene section.
  void setObjectId(const std::string &sceneId, const std::string &objectId);
  bool hasObject() const { return !_objectId.empty(); }
  QString objectName() const;
  // Raw stored name (empty when unset; objectName() falls back to the type
  // name for display).
  QString objectRawName() const;
  QString objectTypeName() const;
  // Why this object is not working, if it is not (a script that does not
  // compile). Shown as a banner rather than a row: the object that most needs
  // to say it is the one whose properties are gone.
  QString objectError() const { return _objectErrorSnapshot; }
  QVariantList objectProperties() const;
  qulonglong objectRevision() const { return _objectRevision; }
  QVariantList objectInputs() const;
  QVariantList objectOutputs() const;
  QVariantMap objectPortValues() const;
  Q_INVOKABLE void setObjectProperty(const QString &name,
                                     const QVariant &value);
  // Assign a reference on the inspected object from a picked id: a resource
  // (refType, e.g. a texture) or a scene object (a graph node's target).
  Q_INVOKABLE void setObjectRefProperty(const QString &name,
                                        const QString &objectId);
  Q_INVOKABLE void setObjectRefPropertyFromAsset(const QString &name,
                                                 const QString &assetPath);
  // Container rows of the inspected object (a Lookup node's table).
  Q_INVOKABLE void setObjectRefListElement(const QString &name, int index,
                                           const QString &objectId);
  Q_INVOKABLE void appendObjectListElement(const QString &name);
  Q_INVOKABLE void removeObjectListElementAt(const QString &name, int index);
  Q_INVOKABLE void setObjectListElementValue(const QString &name, int index,
                                             const QVariant &value);
  Q_INVOKABLE void setObjectListElementKey(const QString &name, int index,
                                           const QString &key);

  void setSceneId(const std::string &sceneId);
  bool hasScene() const { return !_sceneId.empty(); }
  bool isInspectingSceneId(const std::string &sceneId) const;
  QString sceneName() const;
  QVariantList sceneProperties() const;
  Q_INVOKABLE void setSceneProperty(const QString &name, const QVariant &value);

  // Unified scene playback (acts on the active scene shown in the inspector).
  bool sceneRunning() const;
  bool scenePaused() const;
  Q_INVOKABLE void startScene();
  Q_INVOKABLE void stopScene();
  Q_INVOKABLE void pauseScene(); // toggles pause/resume while running
  Q_INVOKABLE void stepScene();

  QString name2d() const;
  bool active2d() const;
  QString tag2d() const;

  float posX2d() const;
  void setPosX2d(float v);
  float posY2d() const;
  void setPosY2d(float v);
  float rot2d() const;
  void setRot2d(float v);
  float scaleX2d() const;
  void setScaleX2d(float v);
  float scaleY2d() const;
  void setScaleY2d(float v);
  float sizeW() const;
  void setSizeW(float v);
  float sizeH() const;
  void setSizeH(float v);
  float pivotX() const;
  void setPivotX(float v);
  float pivotY() const;
  void setPivotY(float v);
  float opacity2d() const;
  void setOpacity2d(float v);

  QVariantList components2d() const;
  QStringList componentTypes2d() const;
  Q_INVOKABLE void addLayerComponent(const QString &typeName);

  // Dropping a script asset onto the component list attaches it, the same way
  // dropping it onto the node's outliner row does.
  Q_INVOKABLE bool canDropComponent(const QString &descriptor) const;
  Q_INVOKABLE bool dropComponent(const QString &descriptor);
  // The same attach, reached from Add Component -> New Script: the asset was
  // just made rather than dragged, and everything after that is identical.
  bool attachScriptAsset(const QString &assetPath);
  Q_INVOKABLE void showAddComponentMenu();
  Q_INVOKABLE void showAddComponentMenu2d();
  Q_INVOKABLE void removeLayerComponentAt(int index);
  Q_INVOKABLE void setLayerComponentProperty(int componentIndex,
                                             const QString &name,
                                             const QVariant &value);

  QString name() const;
  bool active() const;
  QString tag() const;

  float posX() const;
  void setPosX(float v);
  float posY() const;
  void setPosY(float v);
  float posZ() const;
  void setPosZ(float v);

  float scaleX() const;
  void setScaleX(float v);
  float scaleY() const;
  void setScaleY(float v);
  float scaleZ() const;
  void setScaleZ(float v);

  float rotX() const;
  void setRotX(float v);
  float rotY() const;
  void setRotY(float v);
  float rotZ() const;
  void setRotZ(float v);

  // A relative edit (phRelativeChange) of one transform channel -- named as
  // mixed() names it: "posX", "rotY", "sizeW", "opacity2d", ... -- applied to
  // each selected node's own value.
  Q_INVOKABLE void adjustTransform(const QString &channel,
                                   const QVariant &edit);

  QVariantMap positionMeta() const;
  QVariantMap rotationMeta() const;
  QVariantMap scaleMeta() const;

  QVariantList components() const;
  QStringList componentTypes() const;

  Q_INVOKABLE void setResourceFromAssetPath(const QString &assetPath);

  Q_INVOKABLE void addComponent(const QString &typeName);
  Q_INVOKABLE void removeComponentAt(int index);

  Q_INVOKABLE QVariantList getRefCandidates(const QString &typeName) const;
  Q_INVOKABLE void setRefProperty(int componentIndex, const QString &propName,
                                  const QString &objectId);
  Q_INVOKABLE void setRefPropertyFromAsset(int componentIndex,
                                           const QString &propName,
                                           const QString &assetPath);
  Q_INVOKABLE void setRefProperty2d(int componentIndex, const QString &propName,
                                    const QString &objectId);
  Q_INVOKABLE void setRefPropertyFromAsset2d(int componentIndex,
                                             const QString &propName,
                                             const QString &assetPath);
  Q_INVOKABLE void setComponentProperty(int componentIndex, const QString &name,
                                        const QVariant &value);

  // Edit one element of a reference-list property (e.g. MeshRenderer.materials)
  // on a 3D component: by resource id (search dialog) or by asset path (drop).
  Q_INVOKABLE void setComponentRefListElement(int componentIndex,
                                              const QString &propName,
                                              int index,
                                              const QString &objectId);
  Q_INVOKABLE void
  setComponentRefListElementFromAsset(int componentIndex,
                                      const QString &propName, int index,
                                      const QString &assetPath);

  // Resizable list-property editing on a 3D component: append a default
  // element, remove element `index`, or replace a scalar element's value. Each
  // commits the whole container through the command system (the reflected
  // getter returns a copy, so in-place edits stay local until committed).
  Q_INVOKABLE void appendComponentListElement(int componentIndex,
                                              const QString &propName);
  Q_INVOKABLE void removeComponentListElementAt(int componentIndex,
                                                const QString &propName,
                                                int index);
  Q_INVOKABLE void setComponentListElementValue(int componentIndex,
                                                const QString &propName,
                                                int index,
                                                const QVariant &value);
  // Renames one entry of a map property. Rows of a list have no name to change.
  Q_INVOKABLE void setComponentListElementKey(int componentIndex,
                                              const QString &propName,
                                              int index, const QString &key);

  Q_INVOKABLE void setResourceProperty(const QString &name,
                                       const QVariant &value);
  Q_INVOKABLE void setResourceRefProperty(const QString &name,
                                          const QString &objectId);
  Q_INVOKABLE void setResourceRefListElement(const QString &name, int index,
                                             const QString &objectId);
  Q_INVOKABLE void setResourceRefListElementFromAsset(const QString &name,
                                                      int index,
                                                      const QString &assetPath);
  Q_INVOKABLE void appendResourceListElement(const QString &name);
  Q_INVOKABLE void removeResourceListElementAt(const QString &name, int index);
  Q_INVOKABLE void setResourceListElementValue(const QString &name, int index,
                                               const QVariant &value);
  Q_INVOKABLE void setResourceListElementKey(const QString &name, int index,
                                             const QString &key);
  Q_INVOKABLE void setResourceRefPropertyFromAsset(const QString &name,
                                                   const QString &assetPath);
  // The script on a component of the current node: open its code, or take it
  // off. Embedded code opens in the text editor, the way a script asset does.
  // Add a component carrying a script written on the object itself, from the
  // language's own template. The other route -- a script asset -- is the same
  // menu one entry up.
  Q_INVOKABLE bool addEmbeddedScriptComponent(const QString &language,
                                              bool is2d = false);

  Q_INVOKABLE void editComponentScript(int index);
  Q_INVOKABLE void removeComponentScript(int index);
  Q_INVOKABLE void editLayerComponentScript(int index);
  Q_INVOKABLE void removeLayerComponentScript(int index);
  // Point the slot at another script, keeping the values authored against the
  // old one. What a missing script needs: removing and re-adding loses them.
  Q_INVOKABLE void reassignComponentScript(int index);
  Q_INVOKABLE void reassignLayerComponentScript(int index);

  // ── Component cards ──────────────────────────────────────────────────────
  // `index` is the component's place on the active node, as the card's
  // modelData.index says; `is2d` which list it is in. The card's own switches
  // (enabled, locked) are plain property edits: setComponentProperty.
  //
  // The card's menu: Reset, Move Up / Down, Copy, Paste As New, Paste Values,
  // Duplicate, Remove, Collapse / Expand All.
  Q_INVOKABLE void showComponentMenu(int index, bool is2d);
  // Back to a new component's values, here and on the same type of every other
  // selected node. One step to undo.
  Q_INVOKABLE void resetComponent(int index, bool is2d);
  Q_INVOKABLE void copyComponent(int index, bool is2d);
  // What the clipboard holds, as a new component on every selected node.
  Q_INVOKABLE void pasteComponentAsNew(bool is2d);
  // The clipboard's values onto this component and its counterparts.
  Q_INVOKABLE void pasteComponentValues(int index, bool is2d);
  // A command the component's type offers (PhMeta::ComponentCommands), built
  // from it alone, here and on the same type of every other selected node.
  void setComponentCommand(int index, bool is2d, const std::string &command);
  // A copy right after it, on the active node.
  Q_INVOKABLE void duplicateComponent(int index, bool is2d);
  // Reorders the active node: the component at `index` goes in front of the
  // one at `before`, or last when `before` is negative. Dragging a card.
  Q_INVOKABLE void moveComponent(int index, int before, bool is2d);
  // One card up (-1) or down (+1), past components the panel does not show.
  Q_INVOKABLE void moveComponentBy(int index, int step, bool is2d);
  // The drag descriptor a card's header carries out of the panel: the
  // component as an object (PhDragItem), which the outliner takes as "move it
  // onto this node" and a reference field as the object itself.
  Q_INVOKABLE QString componentDrag(int index, bool is2d) const;

  // The transform card's menu: Reset (position, rotation, scale), Copy
  // Transform, Paste Transform -- the latter two on the selection.
  Q_INVOKABLE void showTransformMenu(bool is2d);
  // A row's menu, from a right-click on its label: Reset to Default, Copy
  // Value, Paste Value -- and for a graph node, Drive From a Pin / Remove the
  // Pin. `target` says whose row it is: "node" (a transform
  // row), "component" (the card at `index`), "object" (a graph node) or
  // "resource". `editable` is false for a row that cannot be written.
  Q_INVOKABLE void showPropertyMenu(const QString &target, int index, bool is2d,
                                    const QString &name, bool editable);

  Q_INVOKABLE void runScriptResource();
  Q_INVOKABLE void runScriptResourceWithCode(const QString &code);
  Q_INVOKABLE QVariantList completeScriptResource(const QString &code,
                                                  int cursor) const;

  // ── Unified identity header ──────────────────────────────────────────────
  bool hasHeader() const;
  int selectionCount() const { return _selectionCount; }
  QVariantMap mixed() const { return _mixed; }
  int hiddenComponentCount() const { return _hiddenComponentCount; }
  QString headerIcon() const;
  QString headerColor() const;
  QString headerSceneName() const;
  QString headerTypeName() const;
  QString headerName() const;
  void setHeaderName(const QString &name);
  bool headerNameEditable() const;
  bool headerHasActive() const;
  bool headerActive() const;
  bool headerLocked() const;
  bool headerHasLock() const;
  bool headerLockInherited() const;
  void setHeaderLocked(bool locked);
  bool headerTransformLocked() const;
  void setHeaderTransformLocked(bool locked);
  void setHeaderActive(bool active);
  bool headerHasTag() const;
  QString headerTag() const;
  void setHeaderTag(const QString &tag);
  bool headerHasAssetPath() const;
  QString headerAssetPath() const;
  // The file a scene / asset header renames; empty when the name is not the
  // user's to change (a subresource, a plugin's bundle, a runtime resource).
  QString headerRenamePath() const;
  Q_INVOKABLE void revealAssetPath();

  QString previewKind() const { return _previewKind; }
  QString previewSource() const { return _previewSource; }
  QString previewInfo() const { return _previewInfo; }
  QObject *previewTextureFeed() const;
  bool previewExpanded() const { return _previewExpanded; }
  void setPreviewExpanded(bool expanded);
  QString previewShape() const { return _previewShape; }
  void setPreviewShape(const QString &shape);
  QVariantList previewShapes() const;
  double labelRatio() const { return _labelRatio; }
  void setLabelRatio(double ratio);
  QStringList collapsedCards() const { return _collapsedCards; }
  Q_INVOKABLE void setCardCollapsed(const QString &key, bool collapsed);
  // Every card the panel shows at once (Alt-click on a fold arrow).
  Q_INVOKABLE void setAllCardsCollapsed(bool collapsed);
  bool videoPreviewPlaying() const { return _videoPlaying; }
  bool audioPreviewPlaying() const { return _audioPlaying; }
  double previewPosition() const {
    return _audioPlayback ? _audioPosition : _videoPosition;
  }
  double previewDuration() const { return _previewDuration; }

  // Interactive preview (Unity-style footer). Orbit drags the 3D preview
  // camera (a model's or a material's) by pixel deltas, and reset brings it
  // back to where it started; video plays through a private decoder publishing
  // frames via PhLiveImageProvider; audio plays through a controllable
  // PhAudioPlayer voice (pause/stop/seek/position).
  Q_INVOKABLE void orbitPreview(qreal dx, qreal dy);
  Q_INVOKABLE void resetPreviewView();
  Q_INVOKABLE void setVideoPreviewPlaying(bool playing);
  Q_INVOKABLE void seekVideoPreview(double seconds);
  Q_INVOKABLE void stopVideoPreview();
  Q_INVOKABLE void setAudioPreviewPlaying(bool playing);
  Q_INVOKABLE void seekAudioPreview(double seconds);
  Q_INVOKABLE void stopAudioPreview();
  // Deprecated alias kept for any external caller; use setAudioPreviewPlaying.
  Q_INVOKABLE void playAudioPreview();
  // Re-emit the header signal when external state the header reads (e.g. the
  // owning scene's display name) changes without a selection change.
  void refreshHeader();
  // Re-emit the active selection's change signal so reflected views recompute
  // (e.g. a referenced resource was renamed: ref fields show the new name).
  void refreshSelection();
  // An asset moved: an asset (or one of its subresources) shown here keeps
  // being shown under its new path, and a scene shown here takes its new name.
  void followAssetRename(const QString &oldPath, const QString &newPath);

  // Edit gesture: between beginEdit() and endEdit() property setters apply
  // live without emitting commands; endEdit() emits a single command for the
  // whole gesture (old value captured at the first edit). Setters called
  // outside a gesture emit one command immediately.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();

signals:
  void nodeChanged();
  void revisionChanged();
  void node2dChanged();
  void resourceChanged();
  void scriptRunResultChanged();
  void sceneChanged();
  void objectChanged();
  void objectPortValuesChanged();
  void headerChanged();
  void selectionCountChanged();
  void mixedChanged();
  void previewChanged();
  void previewExpandedChanged();
  void previewShapeChanged();
  void labelRatioChanged();
  void collapsedCardsChanged();
  void playbackChanged();
  // An asset was created from here (New Script), so whatever shows the asset
  // tree has to look again -- it has no other way to learn the file appeared.
  void assetsChanged();
  // Open this object's embedded script in the text editor. The panel does not
  // own docks; the window that does listens for this.
  void scriptEditRequested(const QString &sceneId, const QString &objectId);
  // A scene or an asset is named by its file, so renaming it moves the file;
  // the asset browser does that for every panel.
  void assetRenameRequested(const QString &assetPath, const QString &name);

private:
  void setSelectionCount(int count);
  int _selectionCount = 0;
  // The rest of the shared selection: objects of the panel's object's kind in
  // its scene, which edits reach as well.
  std::vector<std::string> _selectionOthers;
  QVariantMap _mixed;
  int _hiddenComponentCount = 0;
  // Compare the panel's node with the rest of the selection (from `directory`,
  // or the live scene when there is none): mark what differs and keep only
  // the components every one of them has.
  void mergeSelection3d(const PhSceneObjectDirectory *directory);
  void mergeSelection2d(const PhSceneObjectDirectory *directory);
  void setMixed(QVariantMap mixed, int hiddenComponents);
  std::array<std::string, 3> activeIds() const;
  void refreshSelectionSnapshots();
  // Both script-attach routes go through these: resolve a payload into a
  // component, asking which class when the script has several and nothing has
  // said which; then add what was resolved to the node, as one step to undo.
  // Settles which class a payload makes -- asking when the script has several
  // and nothing has said which -- into `slot`. False when it makes nothing.
  bool resolveScriptSlot(const PhDropPayload &payload, PhDropSlot &slot);
  bool addScriptComponents(
      std::vector<std::pair<PhDropPayload, PhDropSlot>> scripts);

  enum class HeaderKind { None, Node3d, Layer, Object, Resource, Scene };
  HeaderKind headerKind() const;
  // The editable object behind the header (node/object), or null for
  // scene/resource. setHeaderName/Active/Tag route a reflected write to it and
  // refresh the active channel, so one path covers all node kinds.
  // `toSelection`: the rest of the selection takes the value too (a node's
  // name is its own; its active and lock switches are the selection's).
  void applyHeaderProperty(std::string name, PhVariant value,
                           bool toSelection = true);

  // After the command history changed (a command landed, undo, redo).
  void refreshFromHistory();
  void clearResourcePropertyChangeConnection();
  void attachResourcePropertyChangeConnection();
  void refreshFromNodeChange(uint64_t revision);
  void refreshFromLocalEdit();
  // Read the just-toggled lock straight from the live scene object so the
  // pending state resolves deterministically, regardless of directory-publish
  // timing.
  void confirmHeaderLockFromRuntime();
  void refreshFromLayerChange(uint64_t revision);
  void refreshFromLocalEdit2d();
  void refreshFromResourceChange(uint64_t revision);
  void refreshFromResourceLocalEdit(bool queueRuntimeUpdate = true);
  void scheduleResourceRefresh(uint64_t revision);
  void queueResourceRuntimeUpdate(PhResource *resource);
  void refreshRotCache() const;
  void refreshComponentSnapshots(bool emitChanged);
  void refreshComponentSnapshot(bool emitChanged);
  void refreshLayerComponentSnapshot(bool emitChanged);

  // While an edit gesture is live (slider drag / typing in a component field),
  // these swallow the model-rebuild signals. nodeChanged reassigns the
  // `components` QVariantList, which makes the property Repeater tear down and
  // recreate its delegates mid-gesture, killing the slider's mouse grab (the
  // handle sticks and the value stops following). The final endEdit() refresh
  // re-syncs the whole panel once, after _editGestureActive is cleared.
  // Take the script off an object, whichever kind of component row asked.
  void removeObjectScript(const QString &objectId, bool is2d);
  void reassignObjectScript(const QString &objectId, bool is2d);
  void emitNodeChanged();
  void emitLayerChanged();
  void emitObjectChanged();
  void emitResourceChanged();
  void emitSceneChanged();
  void emitRevisionChanged();
  void refreshObjectSnapshot(bool emitChanged);
  // Re-read just the selected graph node's live port values (timer-driven);
  // emits objectPortValuesChanged only when the values actually change.
  void refreshObjectPortValues();
  // Start/stop the live port-value timer to match the current selection
  // (active only while a graph node with ports is selected).
  void syncObjectPortTimer();
  void refreshSceneSnapshot(bool emitChanged);
  // Recompute the preview footer for the current selection; async thumbnail
  // results are applied via applyPreviewSource when they land.
  void updatePreview();
  // Tear down orbit session / video playback / texture claim when the
  // selection moves on.
  void resetInteractivePreview();
  // Render the inspected material into the live preview image; false when it
  // is not a material or the render failed.
  bool renderMaterialPreview();
  void stepVideoPreview();
  void stepAudioPreview();
  void stepTexturePreview();
  void stepMediaPreview();

  // Route a Resource-owned property write through the active edit gesture (live
  // apply) or emit a single command when no gesture is active. Scene-owned
  // writes go through applySceneObjectProperty() / the runtime instead.
  void applyResourceProperty(PhObject *target, std::string name,
                             PhVariant value);
  void applySceneObjectProperty(const std::string &sceneId,
                                const std::string &objectId, std::string name,
                                PhVariant value, std::function<void()> refresh,
                                bool toSelection = true);
  // Posts an edit of the panel's object and, when `toSelection`, the same
  // edit of the same thing on every other selected node (the node itself, or
  // its first component of that type) -- one step to undo, or part of the open
  // gesture.
  using EditTarget = std::function<PhObject *(PhScene &)>;
  using EditMaker =
      std::function<std::optional<PhScenePropertyEdit>(PhObject *)>;
  void postEdit(const std::shared_ptr<PhSceneRuntime> &runtime,
                uint64_t sessionId, EditTarget target, EditMaker make,
                bool toSelection = true);
  // A transform property of the panel's node and every other selected node,
  // each from its own current value: changing one channel leaves the others
  // of every node where they were. `valueFor(node, active)` runs on the
  // runtime thread.
  void applyTransform(const std::string &activeId, std::string name,
                      std::function<PhVariant(PhObject *, bool)> valueFor,
                      std::function<void()> refresh);
  // One Euler angle (0 = X) of the panel's node and every other selected node,
  // in degrees.
  void applyEulerChange(int axis, std::function<float(float)> change);
  uint64_t editSessionIdFor(const std::string &sceneId) const;
  void finishEdit(bool refreshAfterCommit);
  bool hasSceneId(const std::string &sceneId) const;
  std::string sceneIdForCurrentEdit() const;
  // Synchronously resolve a scene-local object id to a raw pointer. Only valid
  // for non-threaded runtimes (returns null when threaded) and used for the
  // immediate snapshot / revision reads. Callers use the typed wrappers below.
  template <class T>
  T *resolveSceneObjectById(const std::string &sceneId,
                            const std::string &id) const;
  PhNode3d *resolveNode3dById(const std::string &sceneId,
                              const std::string &nodeId) const;
  PhLayer *resolveLayerById(const std::string &sceneId,
                            const std::string &nodeId) const;
  PhObject *resolveObjectById(const std::string &sceneId,
                              const std::string &objectId) const;
  std::shared_ptr<PhSceneRuntime>
  runtimeForSceneId(const std::string &sceneId) const;
  void postSceneMutationTask(const std::string &sceneId,
                             std::function<void(PhScene &)> task,
                             std::function<void()> refresh);
  // Component edits on the panel's node and every other selected node, as one
  // step to undo. Adding gives each node a component of its own from each of
  // `makers` (made here: making one may load an asset); a node it would
  // conflict with, or that lacks what it requires, or that is locked, is left
  // out. Removing takes the active node's component at `index` and, from the
  // others, their first of the same type.
  template <class NodeT, class ComponentT>
  bool addToSelection(
      const std::string &activeId,
      const std::vector<std::function<std::shared_ptr<ComponentT>()>> &makers,
      std::function<void()> refresh);
  template <class NodeT>
  void removeFromSelection(const std::string &activeId, int index,
                           std::function<void()> refresh);
  // The component values commands (reset, paste values) on the active node's
  // component at `index` and its counterparts, as one step to undo.
  template <class NodeT>
  void setComponentValues(
      int index, std::function<std::unique_ptr<PhCommand>(PhObject *)> make);
  template <class NodeT> void moveComponentOnNode(int index, int to, int step);
  template <class NodeT> void duplicateComponentOnNode(int index);
  // The active node's id and refresh for one list.
  const std::string &componentNodeId(bool is2d) const {
    return is2d ? _node2dId : _nodeId;
  }
  void refreshComponents(bool is2d);
  // Whose row a row menu acts on, resolved on the runtime thread; null for a
  // resource, which lives here.
  std::function<PhObject *(PhScene &)> rowTarget(const QString &target,
                                                 int index, bool is2d) const;
  // The row's value, read where it lives (Copy Value).
  std::string copyRowValue(const QString &target, int index, bool is2d,
                           const std::string &name);
  // A value for the row of each selected object, from its own object.
  void setRowValue(const QString &target, int index, bool is2d,
                   const std::string &name,
                   std::function<PhVariant(PhObject &)> valueFor);
  // Several properties of the selected nodes, as one step named `label`.
  void setNodeValues(
      bool is2d, std::string label,
      std::function<std::vector<std::pair<std::string, PhVariant>>(PhObject &)>
          valuesFor);
  void refreshAfterRuntimePropertyEdit(
      const std::shared_ptr<PhSceneRuntime> &runtime,
      std::function<void()> nonThreadedRefresh);

  // Shared ref-assignment cores for the Resource ref setters. Return whether a
  // write was applied (the caller then refreshes the resource).
  bool assignRefProperty(PhObject *comp, const QString &propName,
                         const QString &objectId);
  bool assignRefPropertyFromAsset(PhObject *comp, const QString &propName,
                                  const QString &assetPath);
  std::shared_ptr<PhResource> resolveResourceById(const QString &objectId);
  // Resolve a dropped asset path to a loaded resource. A "<path>#<localId>"
  // fragment targets a container subresource (opened + published on demand);
  // a plain path targets the asset's own resource.
  std::shared_ptr<PhResource> resolveAssetResource(const QString &assetPath);
  // Shared driver for whole-list mutations on a 3D component (append/remove/
  // scalar-edit): routes through the owning scene runtime. `make` builds the
  // edit from the component resolved inside the runtime task.
  void applyResourceListEdit(
      const std::function<std::optional<PhScenePropertyEdit>(PhObject *)>
          &make);
  void applyObjectEdit(
      std::function<std::optional<PhScenePropertyEdit>(PhObject *)> make);
  void applyComponentListEdit(
      int componentIndex, const QString &propName,
      std::function<std::optional<PhScenePropertyEdit>(PhObject *)> make);

  PhPropertyEditSession _editSession;
  std::string _sceneEditSessionSceneId;
  uint64_t _sceneEditSessionId = 0;
  bool _sceneEditSessionActive = false;

  std::shared_ptr<PhResource> _resource;
  QString _resourceAssetPath; // source asset path of _resource (header)
  QString _scriptRunStatus;
  QString _scriptRunOutput;
  QString _scriptRunValue;
  QString _scriptRunError;
  QString _previewKind;
  QString _previewSource;
  QString _previewInfo;
  QString _previewAssetPath; // guards stale async thumbnail results
  bool _previewExpanded = true;
  QString _previewShape = QStringLiteral("Sphere");
  double _labelRatio = -1.0;
  QStringList _collapsedCards;
  std::unique_ptr<PhScene3dPreview> _orbitPreview;
  std::unique_ptr<PhMaterial3dPreview> _materialPreview;
  std::unique_ptr<PhMediaDecoder> _videoDecoder;
  QTimer *_videoTimer = nullptr;
  bool _videoPlaying = false;
  double _videoPosition = 0.0; // seconds, from the last decoded frame pts
  double _previewDuration = 0.0;
  // Audio plays through a controllable voice; a timer polls its position for
  // the playhead while playing.
  std::shared_ptr<PhAudioPlayer> _audioPlayback;
  QTimer *_audioTimer = nullptr;
  bool _audioPlaying = false;
  double _audioPosition = 0.0;
  // Live texture preview: holds an enable claim while selected; frames are
  // polled and published only when the shared image identity changes.
  std::shared_ptr<PhTextureResource> _previewTexture;
  // The same texture, shown without reading it back wherever that can be
  // done; the frames below are what is shown where it cannot.
  PhLiveTextureFeed *_textureFeed = nullptr;
  const void *_lastTextureFrame = nullptr;
  QTimer *_textureTimer = nullptr;
  // Live media preview: any media input (stream / card) or device with a
  // picture (webcam / depth camera), read the way a Media Player reads it.
  std::unique_ptr<PhMediaPlayback> _previewMedia;
  bool _mediaThumbnailStored = false;
  QTimer *_mediaTimer = nullptr;
  std::string _nodeId;
  std::string _node2dId;
  std::string _objectId;
  std::string _sceneId;
  QString _nodeNameSnapshot;
  QString _nodeTagSnapshot;
  bool _nodeActiveSnapshot = false;
  bool _nodeLockedSnapshot = false;     // effective
  bool _nodeSelfLockedSnapshot = false; // own flag
  bool _nodeTransformLockedSnapshot = false;
  // Locked value the user just requested; holds until the (lagging) directory
  // snapshot confirms it, so an in-flight stale read can't revert the toggle.
  std::optional<bool> _nodeLockPending;
  PhVector3f _nodePositionSnapshot = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f _nodeScaleSnapshot = PhVector3f(1.0f, 1.0f, 1.0f);
  PhQuaternionf _nodeRotationSnapshot = PhQuaternionf::Identity();
  PhVector3f _nodeEulerHintSnapshot = PhVector3f::Zero();
  QString _node2dNameSnapshot;
  QString _node2dTagSnapshot;
  bool _node2dActiveSnapshot = false;
  bool _node2dLockedSnapshot = false;
  bool _node2dSelfLockedSnapshot = false;
  bool _node2dTransformLockedSnapshot = false;
  std::optional<bool> _node2dLockPending;
  PhVector2f _node2dPositionSnapshot = PhVector2f(0.0f, 0.0f);
  float _node2dRotationSnapshot = 0.0f;
  PhVector2f _node2dScaleSnapshot = PhVector2f(1.0f, 1.0f);
  PhVector2f _node2dSizeSnapshot = PhVector2f(0.0f, 0.0f);
  PhVector2f _node2dPivotSnapshot = PhVector2f(0.5f, 0.5f);
  float _node2dOpacitySnapshot = 1.0f;
  QString _objectNameSnapshot;
  QString _objectTypeNameSnapshot;
  bool _objectLockedSnapshot = false;
  bool _objectSelfLockedSnapshot = false;
  QString _objectErrorSnapshot;
  QVariantList _objectPropertiesSnapshot;
  uint64_t _objectRevision = 0;
  QVariantList _objectInputsSnapshot;
  QVariantList _objectOutputsSnapshot;
  QVariantMap _objectPortValuesSnapshot;
  bool _objectHasPorts = false; // gates the live port-value timer
  QTimer *_objectPortTimer = nullptr;
  QString _sceneNameSnapshot;
  QString _sceneTypeSnapshot;
  bool _sceneRunningSnapshot = false;
  bool _scenePausedSnapshot = false;
  QVariantList _scenePropertiesSnapshot;
  QVariantList _componentsSnapshot;
  QVariantList _components2dSnapshot;
  uint64_t _resourcePropertyChangeConnectionId = 0;
  uint64_t _revision = 0;
  uint64_t _pendingRevision = 0;
  bool _resourceRefreshPending = false;
  // True between beginEdit()/endEdit(): suppresses panel rebuilds mid-gesture.
  bool _editGestureActive = false;
  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  PhCommandServer *_cs = nullptr;
  size_t _historyCallbackId = 0;

  // The Euler angles shown for the panel's node, in degrees (see
  // PhQuaternionf::toEulerYXZ). Remade whenever the node is read anew, from
  // its rotation and its hint (PhNode3d::eulerHint): a rotation has more than
  // one Euler triple, and the hint says which one was typed.
  mutable float _cachedRotX = 0.0f;
  mutable float _cachedRotY = 0.0f;
  mutable float _cachedRotZ = 0.0f;
  mutable bool _rotCacheValid = false;
};

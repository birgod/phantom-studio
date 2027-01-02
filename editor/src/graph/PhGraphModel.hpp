#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhSelectionModel.hpp"
#include <core/PhDiagnostic.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhGraph;
class PhGraphScene;
class PhGraphNode;
class PhGraphRunServer;
class PhGraphRunView;
class PhObject;
class PhScriptResource;
class PhSceneFlowView;
class PhShaderGraphView;
class PhShaderNodePreviews;
class PhCommandServer;
class PhImage;
class PhSceneRuntime;
class QMenu;
class QTimer;

// What a node preview's pin held this tick, read on the scene thread. Empty
// (nothing set) when the pin has no value right now.
struct PhGraphPreviewSample {
  std::string nodeId;
  std::string port; // the previewPort key (see PhGraphNode::previewPort)
  // Of a shader graph's pin, which has no value: what is on it is drawn
  // (PhShaderNodePreviews).
  std::string shaderPortId;
  QString portLabel; // as the preview names it
  std::shared_ptr<const PhImage> image;
  // The pin's recent waveform (PhGraphAudioPreview::peaks).
  std::optional<std::vector<float>> peaks;
  int sampleRate = 0;
  int channels = 0;
  std::optional<double> number;
  QString text;

  bool empty() const { return !image && !peaks && !number && text.isEmpty(); }
};

// Bridges a PhGraphScene to QML. Read access is exposed as plain QVariantList
// snapshots (nodes/connections); every edit routes through engine operation
// commands so undo/redo stays unified. Refreshes itself on command history
// changes (undo/redo).
class PH_EDITOR_API PhGraphModel : public QObject {
  Q_OBJECT
  // The runs of a graph that has them, and what its nodes did in one.
  Q_PROPERTY(QObject *runView READ runView CONSTANT)
  // What a shader graph looks like; not available for any other.
  Q_PROPERTY(QObject *shaderView READ shaderView CONSTANT)
  // What a Scene Flow is doing; not available for any other graph.
  Q_PROPERTY(QObject *flowView READ flowView CONSTANT)
  // PhGraphSettings::wires.
  Q_PROPERTY(bool curvedWires READ curvedWires NOTIFY curvedWiresChanged)

public:
  explicit PhGraphModel(QObject *parent = nullptr);
  ~PhGraphModel() override;

  void setSceneId(const std::string &sceneId);
  void setCommandServer(PhCommandServer *cs);
  // Shared selection hub: canvas picks are reported to it and the canvas
  // highlight reflects its current selection.
  void setSelectionModel(PhSelectionModel *selection);
  QObject *runView() const;
  QObject *shaderView() const;
  QObject *flowView() const;
  bool curvedWires() const;

  // Snapshots for QML. Node: {id,name,type,x,y,
  //   inputs:[{id,name,dataType,value}], outputs:[...],
  //   params:[property rows, as PropertyField.qml takes them],
  //   collapsed, paramsVisible, previewVisible,
  //   previewPort (key of the pin shown),
  //   previewPorts:[{key, label} of the pins that can be]};
  // Connection: {id,from,to}.
  Q_INVOKABLE QVariantList nodes() const;
  Q_INVOKABLE QVariantList connections() const;
  // Live dataflow values: {portId: formatted value}, what they were in the run
  // looked at where there is one. Refreshed each update via portValuesChanged
  // while the scene runs (no canvas rebuild). A node's own id has how far it
  // is, 0 to 1, while it is started, or a For Each, and goes on.
  Q_INVOKABLE QVariantMap portValues() const;
  // Live node previews, {nodeId: {kind, port, info, ...}} by what the pin
  // carries: "image" {source: image://phlive URL}, "audio" {peaks: [min, max,
  // ...] oldest first, columns: how many make the whole window}, "number"
  // {values, min, max}, "text" {text}, or "" when nothing has arrived. A pin
  // that goes momentarily empty keeps what it showed last. Refreshed on the
  // port-value cadence.
  Q_INVOKABLE QVariantMap nodePreviews() const;
  // The nodes whose previews the canvas draws right now: open and on screen.
  // Nothing is read for any other node, so a closed or scrolled-away preview
  // costs nothing.
  Q_INVOKABLE void setPreviewNodes(const QStringList &ids);
  // The node kinds the graph shown can have (PhGraph::family).
  Q_INVOKABLE QStringList nodeCatalog() const;

  // Breadcrumb path from the graph root to the currently open group, as
  // [{id,name}] (root has an empty id). Drives the "AAA > BBB > CCC" header.
  Q_INVOKABLE QVariantList breadcrumb() const;
  // Id of the group currently open in the canvas ("" = graph root).
  Q_INVOKABLE QString currentGroupId() const;
  // Descend into a group (must be a group node in the current view).
  Q_INVOKABLE void enterGroup(const QString &id);
  // Ascend to the given breadcrumb depth (0 = root).
  Q_INVOKABLE void exitToDepth(int depth);
  // Wrap the given sibling nodes into a new group in the current view.
  Q_INVOKABLE void groupNodes(const QStringList &ids);

  // The script a node runs. The same actions the property panel offers a
  // component, because it is the same slot on the same kind of object.
  Q_INVOKABLE void removeNodeScript(const QString &nodeId);
  // Point the slot at another script, keeping the values authored against the
  // old one. What a node whose script file is gone needs.
  Q_INVOKABLE void reassignNodeScript(const QString &nodeId);
  // Dissolve a group in the current view, moving its children out.
  Q_INVOKABLE void ungroupNode(const QString &id);
  // Add / remove an interface slot on the currently open group. output=false
  // adds an input, output=true adds an output; exec picks the port kind.
  Q_INVOKABLE void addGroupSlot(bool output, bool exec, const QString &name);
  Q_INVOKABLE void removeGroupSlotForPort(const QString &portId);
  // Rename and/or change the data type or kind (exec=trigger) of the slot
  // behind an anchor pin.
  Q_INVOKABLE void editGroupSlot(const QString &portId, const QString &name,
                                 const QString &dataType, bool exec);
  // The file of the graph being looked at from inside a node that is it, and
  // is not edited here; empty in this graph's own.
  Q_INVOKABLE QString viewedPart() const;
  // Turn a node that is another graph into a group of this one's own.
  Q_INVOKABLE void unpackGraph(const QString &id);
  // Have a group run once for each element of a list.
  Q_INVOKABLE void turnIntoForEach(const QString &id);
  // Make a graph asset of a group, beside this one, and the node that graph.
  Q_INVOKABLE void extractGraph(const QString &id);
  // Copy the graph a node is, and make the node the copy.
  Q_INVOKABLE void duplicateGraph(const QString &id);
  // Open that graph itself.
  Q_INVOKABLE void openGraph(const QString &path) {
    emit graphOpenRequested(path);
  }
  // A drag over the canvas (PhDragItem): what it becomes is put in the group
  // shown, at world x,y.
  Q_INVOKABLE bool canDropItem(const QString &descriptor) const;
  Q_INVOKABLE void dropItem(const QString &descriptor, qreal x, qreal y);

  Q_INVOKABLE QString addNode(const QString &typeName, qreal x, qreal y);
  // Edits on nodes (PhSelectionEdits), each one step to undo however many
  // there are. What they make is selected afterwards; paste goes into the
  // group the canvas shows.
  Q_INVOKABLE void removeNodes(const QStringList &ids);
  Q_INVOKABLE void duplicateNodes(const QStringList &ids);
  Q_INVOKABLE void copyNodes(const QStringList &ids);
  Q_INVOKABLE void cutNodes(const QStringList &ids);
  Q_INVOKABLE void pasteNodes();
  Q_INVOKABLE void setNodePosition(const QString &id, qreal x, qreal y);
  Q_INVOKABLE void setNodeProperty(const QString &id, const QString &name,
                                   const QVariant &value);
  // "New ..." of a row (PhMeta::NewAsset): make the asset, choose it, open it.
  // Chosen from here because making it rebuilds the rows, the one that asked
  // with them.
  Q_INVOKABLE void newNodeAsset(const QString &id, const QString &name,
                                const QString &typeName);
  // The same value on several nodes, as one step to undo (collapse or open
  // the previews of a whole selection).
  Q_INVOKABLE void setNodesProperty(const QStringList &ids, const QString &name,
                                    const QVariant &value);
  // Assign a reference row from a picked id: a resource (refType, e.g. a
  // texture) or a scene object (a target). Same resolution as the panel's.
  Q_INVOKABLE void setNodeRefProperty(const QString &id, const QString &name,
                                      const QString &refId);
  Q_INVOKABLE void setNodeRefPropertyFromAsset(const QString &id,
                                               const QString &name,
                                               const QString &assetPath);
  // What a reference row's picker offers (PhPropertyModel::getRefCandidates).
  Q_INVOKABLE QVariantList refCandidates(const QString &typeName) const;
  // Edit gesture: between beginEdit() and endEdit(), node property / position
  // edits apply live without rebuilding the graph; endEdit() emits a single
  // command for the whole gesture and one graphChanged.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();
  // Bracket a node-drag gesture so the per-node position edits collapse into a
  // single undo step (command group). Ordered with the property-edit tasks.
  Q_INVOKABLE void beginNodeDrag();
  Q_INVOKABLE void endNodeDrag();
  Q_INVOKABLE bool connectPorts(const QString &fromPortId,
                                const QString &toPortId);
  Q_INVOKABLE void removeConnection(const QString &id);
  // Where a wire goes on its way from its output to its input: {x, y} each.
  Q_INVOKABLE void setConnectionPoints(const QString &id,
                                       const QVariantList &points);

  // Evaluate the graph once (dataflow), then refresh so QML can read values.
  // Run/stop is unified in the Inspector (PhPropertyModel scene controls); this
  // model only repaints live values while the scene is running on the loop.
  Q_INVOKABLE void process();
  Q_INVOKABLE void executeNode(const QString &id);
  // `runId` of the graph shown again from the node `id`
  // (PhGraphRunServer::rerunGraph), and shows that run.
  Q_INVOKABLE void runFromNode(const QString &id, const QString &runId);
  // Says `message` to the Chat Trigger `nodeId` as its page would: the id to
  // ask chatAnswer with, empty when there is no such node.
  Q_INVOKABLE QString askChat(const QString &nodeId, const QString &message,
                              const QString &session);
  // {state: waiting / answered / failed, answer, error}.
  Q_INVOKABLE QVariantMap chatAnswer(const QString &nodeId, const QString &id);
  // End a node that is started, or a For Each, once it has put things in order.
  Q_INVOKABLE void endSession(const QString &id);

  Q_INVOKABLE void refresh();

  // Runtime update rate of the bound scene (0 when none). The graph has no
  // rendered viewport, so only this scene-side FPS is exposed.
  Q_INVOKABLE float sceneFps() const;

  // The canvas's new selection, reported to the hub: `activeId` is the node
  // clicked last. Nothing selected picks the scene itself.
  Q_INVOKABLE void setSelection(const QStringList &ids,
                                const QString &activeId);

  // Focus/frame a node: navigate into its group (if any) and ask the canvas to
  // center on it. Driven by outliner double-click via the selection hub.
  Q_INVOKABLE void focusNode(const QString &id);
  // How high `text` is in the editor's font, wrapped at `width`: a comment is
  // as high as what it says.
  Q_INVOKABLE qreal textHeight(const QString &text, qreal width,
                               int pixelSize) const;

  // Native context menus, shown at the global cursor position so they escape
  // the QQuickWidget panel (and its zoom/pan transform) without clipping.
  Q_INVOKABLE void showNodeMenu(const QString &id);
  Q_INVOKABLE void showAddMenu(qreal worldX, qreal worldY);
  // Which of the node's pins its preview shows.
  Q_INVOKABLE void showPreviewPortMenu(const QString &id);
  // Of a wire from scene to scene: whether its picture is waited for
  // (PhSceneWireSync). Any other has no menu.
  Q_INVOKABLE void showWireMenu(const QString &id);
  Q_INVOKABLE void setWireSync(const QString &id, int sync);

signals:
  void graphChanged();
  void portValuesChanged();
  void nodePreviewsChanged();
  void breadcrumbChanged();
  void curvedWiresChanged();
  // The canvas should mark these nodes as selected (empty clears).
  void selectionChanged(const QStringList &ids, const QString &activeId);
  // The canvas should center the view on this node (after any navigation).
  void nodeFocusRequested(const QString &id);
  // A new asset was written from here (a script node's file), so whatever
  // lists assets should look again.
  void assetsChanged();
  // Open another graph of the project, by its asset's path. The panel does not
  // own docks; the window that does listens for this.
  void graphOpenRequested(const QString &assetPath);

private:
  // Run the script asset's class on the node (New Script, Reassign Script),
  // keeping the values authored against the old one.
  void attachNodeScript(const QString &nodeId, const QString &assetPath,
                        const QString &className);
  void assignNodeScript(const std::string &id,
                        std::shared_ptr<PhScriptResource> script,
                        const std::string &className);
  // Mirror the hub's selection onto the canvas highlight.
  void reflectSelection(const PhSelectionModel::Selection &selection);
  // The hub's selection when it is nodes of this graph.
  QStringList selectedNodeIds() const;
  // What a menu on node `id` acts on: the selection when `id` is part of it.
  QStringList nodesFor(const QString &id) const;
  bool hasCurrentGraphScene() const;
  // PhGraph::family of the graph shown.
  QString graphFamily() const;
  // PhContainerNode::contentsFamily of what is shown from inside.
  QString insideFamily() const;
  // The path of a scene, by its asset's id; empty for none.
  QString scenePathOf(const QString &asset) const;
  // The scenes among what is dropped on a Scene Flow, by their assets' ids, and
  // what they become there: a state, or a Scene node each inside of one.
  QStringList droppedScenes(const QString &descriptor) const;
  void dropScenes(const QStringList &scenes, qreal x, qreal y);
  void addMadeNodes(std::vector<std::shared_ptr<PhGraphNode>> made, qreal x,
                    qreal y);
  QString sceneAssetPath() const;
  // The project's other graphs: name and path.
  QList<std::pair<QString, QString>> projectGraphs() const;
  void addGraphs(const QStringList &paths, qreal x, qreal y);
  void
  makeGraphOf(const QString &id,
              const std::function<PhDiagnostic(PhGraphRunServer &, PhObject *,
                                               const std::string &)> &make);
  std::shared_ptr<PhSceneRuntime> runtimeForScene() const;
  std::shared_ptr<PhSceneRuntime>
  runtimeForSceneId(const std::string &sceneId) const;
  void finishPropertyEdit(bool refreshAfterCommit);
  // One checkable entry per pin the preview of `node` (a snapshot) can show.
  void addPreviewPortActions(QMenu &menu, const QString &id,
                             const QVariantMap &node);
  // Fold the commands executed until endCommandGroup() into one undo step.
  void beginCommandGroup(const std::string &label);
  void endCommandGroup();
  // Selects the nodes this graph got since the last snapshot: call it after the
  // change and before refresh().
  void selectNew();
  bool runSceneTask(std::function<void(PhGraph &)> task,
                    bool refreshWhenThreaded = true);
  bool applyGraphPropertyEdit(
      std::function<std::optional<PhScenePropertyEdit>(PhGraph &)> make);
  void rebuildSnapshots(bool emitChanged = true);
  // refresh() once the tasks the graph's runtime already has queued have run.
  void refreshAfterQueuedTasks();
  // Tells _runView what the canvas shows.
  void showRunsOfView();
  void rebuildPortValues();
  // Turn the latest samples into the {nodeId: preview} snapshot: publish new
  // frames to PhLiveImageProvider, extend the waveform / plot histories.
  void applyNodePreviews(std::vector<PhGraphPreviewSample> samples);
  void clearNodePreviews();

private:
  std::string _sceneId;
  PhGraphRunView *_runView = nullptr;
  PhShaderGraphView *_shaderView = nullptr;
  PhSceneFlowView *_flowView = nullptr;
  std::unique_ptr<PhShaderNodePreviews> _shaderPreviews;
  // Group ids from the graph root to the currently open sub-graph (empty =
  // root). All snapshots and structural edits are scoped to this container.
  std::vector<std::string> _containerPath;
  QVariantList _breadcrumbSnapshot;
  PhCommandServer *_cs = nullptr;
  PhSelectionModel *_selection = nullptr;
  std::string _propertyEditSceneId;
  uint64_t _propertyEditSessionId = 0;
  bool _propertyEditActive = false;
  QVariantList _nodesSnapshot;
  QVariantList _connectionsSnapshot;
  QVariantMap _portValuesSnapshot;
  // What the nodes' properties were when the canvas was last built: a
  // property changed while running (a pin, Set Property, a script) builds it
  // again, at most four times a second.
  uint64_t _paramSignature = 0;
  qint64 _paramRebuiltAt = 0;
  void noteParamSignature(uint64_t signature);
  QVariantMap _nodePreviewsSnapshot;
  // Live-provider key → identity of the frame last published under it.
  QHash<QString, const void *> _publishedPreviews;
  // What the plot previews have seen so far, per node. A preview that closes
  // takes its history with it. (A waveform's history is the engine's:
  // PhGraphAudioPreview.)
  struct PreviewHistory {
    std::string port;
    QVariantList points;
    int steady = 0; // trailing samples equal to the last one
  };
  QHash<QString, PreviewHistory> _previewHistory;
  std::vector<std::string> _previewNodeIds;
  uint64_t _historyCallbackId = 0;
  uint64_t _pluginsCallbackId = 0;
  uint64_t _settingsCallbackId = 0;
  // Repaints the canvas on a timer while the scene is running so live port
  // values are visible (evaluation itself is driven by the engine loop).
  QTimer *_refreshTimer = nullptr;
};

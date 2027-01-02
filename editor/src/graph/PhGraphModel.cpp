#include "graph/PhGraphModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhNewAsset.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhLiveImageProvider.hpp"
#include "common/PhSelectionEdits.hpp"
#include "graph/PhGraphRunView.hpp"
#include "graph/PhSceneFlowView.hpp"
#include "graph/PhShaderGraphView.hpp"
#include "graph/PhShaderNodePreviews.hpp"
#include "property/PhReflectedProperties.hpp"
#include "script/PhScriptCreate.hpp"
#include "settings/PhGraphSettings.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/graph/PhAddGraphNodeCommand.hpp>
#include <command/graph/PhAddGroupSlotCommand.hpp>
#include <command/graph/PhConnectGraphCommand.hpp>
#include <command/graph/PhDisconnectGraphCommand.hpp>
#include <command/graph/PhEditGroupSlotCommand.hpp>
#include <command/graph/PhGroupNodesCommand.hpp>
#include <command/graph/PhRemoveGraphNodeCommand.hpp>
#include <command/graph/PhRemoveGroupSlotCommand.hpp>
#include <command/graph/PhTurnIntoForEachCommand.hpp>
#include <command/graph/PhUngroupNodesCommand.hpp>
#include <command/graph/PhUnpackGraphCommand.hpp>
#include <core/PhDateTime.hpp>
#include <core/PhImage.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectRegistry.hpp>
#include <core/PhRef.hpp>
#include <graph/PhAbsentGraphNode.hpp>
#include <graph/PhAsyncGraphNode.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphAudioPreview.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/ai/PhChatTriggerNode.hpp>
#include <graph/nodes/flow/PhForEachNode.hpp>
#include <graph/nodes/flow/PhStateMachineNode.hpp>
#include <graph/nodes/geometry/PhGeometryNode.hpp>
#include <graph/nodes/graph/PhCommentNode.hpp>
#include <graph/nodes/graph/PhGraphPartNode.hpp>
#include <graph/nodes/math/PhExpressionNode.hpp>
#include <graph/nodes/music/PhVoicesNode.hpp>
#include <graph/run/PhGraphLibrary.hpp>
#include <graph/run/PhGraphRunServer.hpp>
#include <math/PhVector.hpp>
#include <ml/PhTensor.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhBaseClassInfo.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/PhResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhCompiledGraphResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/graph/PhShaderFunctionResource.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/PhSceneFlow.hpp>
#include <scene/graph/nodes/states/PhFlowSceneNode.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <unordered_set>

namespace {
QVariantList buildNodeSnapshot(PhGraphContainer &container);
QVariantMap buildPortValuesSnapshot(PhGraphContainer &container);
uint64_t paramSignature(PhGraphScene &scene, PhGraphContainer &container);
void showShaderIssues(const std::vector<PhShaderGraphIssue> &issues,
                      PhGraph &graph, QVariantList &nodes);
QVariantList buildConnectionSnapshot(PhGraphContainer &container);
QString nodeTypeLabel(const QString &typeName);

using PhPreviewSamples = std::vector<PhGraphPreviewSample>;
PhPreviewSamples buildPreviewSamples(PhGraph &graph,
                                     PhGraphContainer &container,
                                     const std::vector<std::string> &nodeIds);

// Container the canvas currently shows, resolved from the model's group path.
// Returns null if the path is stale (a group along it was deleted).
PhGraphContainer *containerForPath(PhGraph &scene,
                                   const std::vector<std::string> &path) {
  PhGraphContainer *container = &scene.rootContainer();
  for (const auto &groupId : path) {
    auto *group = dynamic_cast<PhContainerNode *>(container->findNode(groupId));
    if (!group)
      return nullptr;
    container = &group->container();
  }
  return container;
}

// The file a node that is another graph is, or empty.
QString partPathOf(const PhGraphPartNode &part) {
  if (part.asset().empty())
    return {};
  return QString::fromStdString(PhEditor::engine()
                                    .getSubsystem<PhGraphRunServer>()
                                    .library()
                                    .find(part.asset())
                                    ->assetPath);
}

QVariantList buildBreadcrumb(PhGraph &scene,
                             const std::vector<std::string> &path) {
  QVariantList out;
  QVariantMap root;
  root["id"] = QString();
  // What its runs are known by (PhGraphRunInfo::graphId).
  root["graphId"] = QString::fromStdString(scene.id());
  root["name"] = QStringLiteral("Root");
  root["isOneShot"] = scene.execution() == PhGraphExecution::OneShot;
  out.append(root);
  for (const auto &groupId : path) {
    auto *node = scene.findNodeRecursive(groupId);
    QVariantMap m;
    m["id"] = QString::fromStdString(groupId);
    m["name"] = node ? QString::fromStdString(node->name())
                     : QStringLiteral("(missing)");
    const auto *part = dynamic_cast<PhGraphPartNode *>(node);
    m["part"] = part ? partPathOf(*part) : QString();
    m["isEach"] = dynamic_cast<PhForEachNode *>(node) != nullptr;
    // What alone goes into it (PhContainerNode::contentsFamily).
    const auto *group = dynamic_cast<PhContainerNode *>(node);
    m["insideFamily"] =
        group ? QString::fromStdString(group->contentsFamily()) : QString();
    if (const auto *set = dynamic_cast<PhSceneSetNode *>(node)) {
      QStringList scenes;
      for (const std::string &scene : set->allScenes())
        scenes << QString::fromStdString(scene);
      m["scenes"] = scenes;
    }
    out.append(m);
  }
  return out;
}

// The states of a Scene Flow, in groups and out of them.
QVariantList buildStateList(const PhGraphContainer &container) {
  QVariantList out;
  for (PhGraphNode *node : container.nodes())
    if (const auto *state = dynamic_cast<PhSceneStateNode *>(node))
      out.append(QVariantMap{{"id", QString::fromStdString(state->id())},
                             {"name", QString::fromStdString(state->name())}});
    else if (const auto *group = dynamic_cast<PhContainerNode *>(node))
      out.append(buildStateList(group->container()));
  return out;
}

// What the pins of a Scene node stand for, by their ports.
void addScenePins(const PhFlowSceneNode &node, QVariantMap &m) {
  m["sceneAsset"] = QString::fromStdString(node.sceneAsset());
  QVariantList inputs;
  QVariantList outputs;
  for (const PhGraphPort *port : node.allPorts())
    if (const PhFlowScenePin *pin = node.pinOf(*port))
      (port->isInput() ? inputs : outputs)
          .append(
              QVariantMap{{"port", QString::fromStdString(port->id())},
                          {"objectId", QString::fromStdString(pin->objectId)}});
  m["inputPins"] = inputs;
  m["outputPins"] = outputs;
}

QString previewKeyFor(const std::string &sceneId, const std::string &nodeId) {
  return QStringLiteral("graph/%1/%2")
      .arg(QString::fromStdString(sceneId), QString::fromStdString(nodeId));
}
// What a node says of how it is, when it has a status of that kind.
PhDiagnostic statusOf(const PhGraphNode &node) {
  // Its own, or what every one of its kind has.
  PhTypeInfo *type = node.typeInfo();
  void *at = nullptr;
  const PhPropertyInfo *status =
      type ? type->resolveProperty("status", &const_cast<PhGraphNode &>(node),
                                   &at)
           : nullptr;
  if (!status)
    return {};
  const PhVariant now = status->getValue(at);
  const auto said = now.getAs<PhDiagnostic>();
  return said ? *said : PhDiagnostic();
}

} // namespace

PhGraphModel::PhGraphModel(QObject *parent) : QObject(parent) {
  // Always-on value repaint: while the scene runs (started from the
  // Inspector), emit the lightweight portValuesChanged so QML refreshes live
  // port values without rebuilding the canvas — a full graphChanged rebuild
  // every repaint would destroy in-progress edits and drags. Evaluation itself
  // is driven by runtime update on the scene loop.
  _runView = new PhGraphRunView(this);
  connect(_runView, &PhGraphRunView::changed, this,
          &PhGraphModel::portValuesChanged);
  _shaderView = new PhShaderGraphView(this);
  connect(_shaderView, &PhShaderGraphView::issuesChanged, this,
          &PhGraphModel::refresh);
  _flowView = new PhSceneFlowView(this);
  connect(_flowView, &PhSceneFlowView::sceneEdited, this,
          &PhGraphModel::graphOpenRequested);
  _shaderPreviews = std::make_unique<PhShaderNodePreviews>();
  _refreshTimer = new QTimer(this);
  _refreshTimer->setInterval(33);
  connect(_refreshTimer, &QTimer::timeout, this, [this]() {
    if (_sceneId.empty())
      return;
    rebuildPortValues();
    _runView->poll();
    _shaderView->poll();
    _flowView->poll();
    _shaderPreviews->poll();
  });
  _refreshTimer->start();
  // A plugin turned on gives an open graph its nodes back (PhSceneServer), on
  // the scene's thread and not as a command: no history change says so.
  if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>()) {
    QPointer<PhGraphModel> guard(this);
    _pluginsCallbackId =
        plugins->changed().connect([guard](const PhPluginsChangedEvent &event) {
          if (!event.started.empty() && guard)
            QMetaObject::invokeMethod(guard,
                                      &PhGraphModel::refreshAfterQueuedTasks,
                                      Qt::QueuedConnection);
        });
  }
  if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>()) {
    QPointer<PhGraphModel> guard(this);
    _settingsCallbackId = settings->changed().connect(
        [guard](const PhSettingsChangedEvent &event) {
          if (guard && event.type == PhTypeRegistry::getType<PhGraphSettings>())
            QMetaObject::invokeMethod(guard, &PhGraphModel::curvedWiresChanged,
                                      Qt::QueuedConnection);
        });
  }
}

PhGraphModel::~PhGraphModel() {
  if (_settingsCallbackId)
    if (auto *settings = PhEditor::engine().findSubsystem<PhSettingsServer>())
      settings->changed().disconnect(_settingsCallbackId);
  if (_pluginsCallbackId)
    if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>())
      plugins->changed().disconnect(_pluginsCallbackId);
  finishPropertyEdit(false);
  clearNodePreviews();
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);
}

bool PhGraphModel::curvedWires() const {
  const auto *settings = PhSettingsServer::section<PhGraphSettings>();
  return settings && settings->wires == PhGraphWires::Curved;
}

void PhGraphModel::setSceneId(const std::string &sceneId) {
  const std::string nextSceneId = sceneId;
  if (_sceneId == nextSceneId)
    return;
  finishPropertyEdit(false);
  clearNodePreviews(); // keys embed the old scene id
  _sceneId = nextSceneId;
  _containerPath.clear();
  _nodesSnapshot.clear();
  _connectionsSnapshot.clear();
  _portValuesSnapshot.clear();
  refresh();
}

void PhGraphModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (_cs) {
    QPointer<PhGraphModel> guard(this);
    _historyCallbackId =
        _cs->historyChanged().connect([guard](const PhHistoryChangedEvent &) {
          if (guard)
            QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                      Qt::QueuedConnection);
        });
  }
}

void PhGraphModel::refresh() { rebuildSnapshots(true); }

void PhGraphModel::refreshAfterQueuedTasks() {
  if (auto runtime = runtimeForScene()) {
    QPointer<PhGraphModel> guard(this);
    runtime->postTask([guard](PhScene &) {
      if (guard)
        QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                  Qt::QueuedConnection);
    });
  }
}

QObject *PhGraphModel::runView() const { return _runView; }
QObject *PhGraphModel::shaderView() const { return _shaderView; }
QObject *PhGraphModel::flowView() const { return _flowView; }

bool PhGraphModel::hasCurrentGraphScene() const {
  if (_sceneId.empty())
    return false;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  auto type = ss.findSceneTypeForId(_sceneId);
  return type && *type == PhScene::SceneType::SceneGraph;
}

std::shared_ptr<PhSceneRuntime> PhGraphModel::runtimeForScene() const {
  return runtimeForSceneId(_sceneId);
}

float PhGraphModel::sceneFps() const {
  auto runtime = runtimeForScene();
  return runtime ? runtime->currentFPS() : 0.0f;
}

std::shared_ptr<PhSceneRuntime>
PhGraphModel::runtimeForSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return nullptr;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  return ss.findRuntimeForSceneId(sceneId);
}

void PhGraphModel::finishPropertyEdit(bool refreshAfterCommit) {
  if (!_propertyEditActive)
    return;

  const std::string sceneId = _propertyEditSceneId;
  const uint64_t sessionId = _propertyEditSessionId;
  _propertyEditSceneId.clear();
  _propertyEditSessionId = 0;
  _propertyEditActive = false;

  if (auto runtime = runtimeForSceneId(sceneId)) {
    const bool threaded = runtime->isThreaded();
    runtime->endPropertyEdit(sessionId, _cs);
    if (refreshAfterCommit) {
      if (threaded) {
        QPointer<PhGraphModel> guard(this);
        runtime->postTask([guard](PhScene &) {
          if (guard)
            QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                      Qt::QueuedConnection);
        });
      } else {
        runtime->flush();
        refresh();
      }
    } else if (!threaded) {
      runtime->flush();
    }
  }
}

bool PhGraphModel::runSceneTask(std::function<void(PhGraph &)> task,
                                bool refreshWhenThreaded) {
  if (!hasCurrentGraphScene() || !task)
    return false;

  auto wrapped = [task = std::move(task)](PhScene &scene) {
    if (scene.sceneType() == PhScene::SceneType::SceneGraph)
      task(static_cast<PhGraphScene &>(scene).graph());
  };

  if (auto runtime = runtimeForScene()) {
    if (runtime->isThreaded()) {
      QPointer<PhGraphModel> guard(this);
      runtime->postTask([guard, wrapped = std::move(wrapped),
                         refreshWhenThreaded](PhScene &scene) mutable {
        wrapped(scene);
        if (refreshWhenThreaded && guard)
          QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                    Qt::QueuedConnection);
      });
      return false;
    }
    runtime->postTask(std::move(wrapped));
    runtime->flush();
    return true;
  }
  return false;
}

bool PhGraphModel::applyGraphPropertyEdit(
    std::function<std::optional<PhScenePropertyEdit>(PhGraph &)> make) {
  if (!hasCurrentGraphScene() || !make)
    return false;

  const uint64_t sessionId =
      _propertyEditActive && _propertyEditSceneId == _sceneId
          ? _propertyEditSessionId
          : 0;

  if (auto runtime = runtimeForScene()) {
    const bool threaded = runtime->isThreaded();
    runtime->postPropertyEdit(
        sessionId,
        [make = std::move(make)](
            PhScene &scene) mutable -> std::optional<PhScenePropertyEdit> {
          if (scene.sceneType() != PhScene::SceneType::SceneGraph)
            return std::nullopt;
          return make(static_cast<PhGraphScene &>(scene).graph());
        },
        _cs);

    if (sessionId == 0) {
      if (threaded) {
        QPointer<PhGraphModel> guard(this);
        runtime->postTask([guard](PhScene &) {
          if (guard)
            QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                      Qt::QueuedConnection);
        });
      } else {
        runtime->flush();
        refresh();
      }
    } else if (!threaded) {
      runtime->flush();
    }
    return !threaded;
  }

  return false;
}

void PhGraphModel::rebuildSnapshots(bool emitChanged) {
  if (!hasCurrentGraphScene()) {
    _nodesSnapshot.clear();
    _connectionsSnapshot.clear();
    _portValuesSnapshot.clear();
    if (emitChanged)
      emit graphChanged();
    return;
  }

  const std::vector<std::string> path = _containerPath;

  auto apply = [this, emitChanged](QVariantList nodes, QVariantList connections,
                                   QVariantMap portValues,
                                   QVariantList breadcrumb, uint64_t params) {
    _paramSignature = params;
    _nodesSnapshot = std::move(nodes);
    _connectionsSnapshot = std::move(connections);
    _portValuesSnapshot = std::move(portValues);
    _breadcrumbSnapshot = std::move(breadcrumb);
    showRunsOfView();
    if (emitChanged)
      emit graphChanged();
    emit portValuesChanged();
    emit breadcrumbChanged();
  };

  // Resolve the visible container from the group path; fall back to root if the
  // path went stale (a group was deleted out from under us).
  auto build = [path, geometryIssues = _shaderView->issues()](
                   PhGraphScene &scene, QVariantList &nodes,
                   QVariantList &connections, QVariantMap &portValues,
                   QVariantList &breadcrumb, uint64_t &params) {
    PhGraph &graph = scene.graph();
    PhGraphContainer *container = containerForPath(graph, path);
    std::vector<std::string> effectivePath = path;
    if (!container) {
      container = &graph.rootContainer();
      effectivePath.clear();
    }
    nodes = buildNodeSnapshot(*container);
    connections = buildConnectionSnapshot(*container);
    portValues = buildPortValuesSnapshot(*container);
    breadcrumb = buildBreadcrumb(graph, effectivePath);
    QVariantMap root = breadcrumb.front().toMap();
    root["family"] = QString::fromStdString(graph.family());
    root["extraFamily"] = QString::fromStdString(graph.extraFamily());
    if (dynamic_cast<PhSceneFlow *>(&scene)) {
      root["isSceneFlow"] = true;
      root["states"] = buildStateList(graph.rootContainer());
    }
    // A Graph's model: its runs and the nodes that are it have its values. A
    // shader graph is an asset too, and has no runs.
    root["isModel"] = scene.editsGraph() && graph.family().empty();
    if (const auto edited = scene.editedResource();
        edited && !graph.family().empty())
      root["shaderModelId"] = QString::fromStdString(edited->id());
    if (const auto shader = std::dynamic_pointer_cast<PhCompiledGraphResource>(
            scene.editedResource())) {
      root["shaderGraphId"] = QString::fromStdString(shader->id());
      showShaderIssues(shader->issues(), graph, nodes);
      showShaderIssues(geometryIssues, graph, nodes);
    }
    breadcrumb.front() = root;
    params = paramSignature(scene, *container);
  };

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantList nodes;
      QVariantList connections;
      QVariantMap portValues;
      QVariantList breadcrumb;
      uint64_t params = 0;
      runtime->runTaskSync([&](PhScene &scene) mutable {
        if (scene.sceneType() != PhScene::SceneType::SceneGraph)
          return;
        build(static_cast<PhGraphScene &>(scene), nodes, connections,
              portValues, breadcrumb, params);
      });
      apply(std::move(nodes), std::move(connections), std::move(portValues),
            std::move(breadcrumb), params);
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask(
        [guard, sceneId, emitChanged, build](PhScene &scene) mutable {
          if (scene.sceneType() != PhScene::SceneType::SceneGraph)
            return;
          QVariantList nodes;
          QVariantList connections;
          QVariantMap portValues;
          QVariantList breadcrumb;
          uint64_t params = 0;
          build(static_cast<PhGraphScene &>(scene), nodes, connections,
                portValues, breadcrumb, params);
          if (!guard)
            return;
          QMetaObject::invokeMethod(
              guard,
              [guard, sceneId, emitChanged, nodes = std::move(nodes),
               connections = std::move(connections),
               portValues = std::move(portValues),
               breadcrumb = std::move(breadcrumb), params]() mutable {
                if (!guard || guard->_sceneId != sceneId)
                  return;
                guard->_paramSignature = params;
                guard->_nodesSnapshot = std::move(nodes);
                guard->_connectionsSnapshot = std::move(connections);
                guard->_portValuesSnapshot = std::move(portValues);
                guard->_breadcrumbSnapshot = std::move(breadcrumb);
                guard->showRunsOfView();
                if (emitChanged)
                  emit guard->graphChanged();
                emit guard->portValuesChanged();
                emit guard->breadcrumbChanged();
              },
              Qt::QueuedConnection);
        });
    return;
  }

  _nodesSnapshot.clear();
  _connectionsSnapshot.clear();
  _portValuesSnapshot.clear();
  if (emitChanged)
    emit graphChanged();
}

void PhGraphModel::showRunsOfView() {
  bool isOneShot = false;
  std::vector<std::string> inside;
  const std::string graphId = _breadcrumbSnapshot.isEmpty()
                                  ? std::string()
                                  : _breadcrumbSnapshot.front()
                                        .toMap()
                                        .value("graphId")
                                        .toString()
                                        .toStdString();
  for (const auto &entry : _breadcrumbSnapshot) {
    const QVariantMap level = entry.toMap();
    isOneShot = isOneShot || level.value("isOneShot").toBool();
    if (level.value("isEach").toBool())
      inside.push_back(level.value("id").toString().toStdString());
  }
  const bool isModel =
      !_breadcrumbSnapshot.isEmpty() &&
      _breadcrumbSnapshot.front().toMap().value("isModel").toBool();
  _runView->setView(graphId, isOneShot, isModel, std::move(inside));
  const QVariantMap root = _breadcrumbSnapshot.isEmpty()
                               ? QVariantMap()
                               : _breadcrumbSnapshot.front().toMap();
  _shaderView->setGraph(root.value("shaderGraphId").toString().toStdString());
  _shaderPreviews->setGraph(
      root.value("shaderModelId").toString().toStdString());
  _flowView->setView(_sceneId, _cs, _breadcrumbSnapshot, _nodesSnapshot,
                     _connectionsSnapshot);
}

void PhGraphModel::rebuildPortValues() {
  if (!hasCurrentGraphScene()) {
    _portValuesSnapshot.clear();
    emit portValuesChanged();
    clearNodePreviews();
    return;
  }

  const std::vector<std::string> path = _containerPath;
  auto resolve = [path](PhGraph &graph) {
    PhGraphContainer *container = containerForPath(graph, path);
    return container ? container : &graph.rootContainer();
  };
  const std::vector<std::string> previewIds = _previewNodeIds;

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantMap values;
      PhPreviewSamples samples;
      uint64_t params = 0;
      runtime->runTaskSync(
          [&values, &samples, &params, &previewIds, resolve](PhScene &scene) {
            if (scene.sceneType() != PhScene::SceneType::SceneGraph)
              return;
            auto &graphScene = static_cast<PhGraphScene &>(scene);
            auto &graph = graphScene.graph();
            auto *container = resolve(graph);
            values = buildPortValuesSnapshot(*container);
            samples = buildPreviewSamples(graph, *container, previewIds);
            params = paramSignature(graphScene, *container);
          });
      _portValuesSnapshot = std::move(values);
      emit portValuesChanged();
      applyNodePreviews(samples);
      noteParamSignature(params);
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask([guard, sceneId, previewIds, resolve](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneGraph)
        return;
      auto &graphScene = static_cast<PhGraphScene &>(scene);
      auto &graph = graphScene.graph();
      auto *container = resolve(graph);
      QVariantMap values = buildPortValuesSnapshot(*container);
      PhPreviewSamples samples =
          buildPreviewSamples(graph, *container, previewIds);
      const uint64_t params = paramSignature(graphScene, *container);
      if (!guard)
        return;
      QMetaObject::invokeMethod(
          guard,
          [guard, sceneId, values = std::move(values),
           samples = std::move(samples), params]() mutable {
            if (!guard || guard->_sceneId != sceneId)
              return;
            guard->_portValuesSnapshot = std::move(values);
            emit guard->portValuesChanged();
            guard->applyNodePreviews(samples);
            guard->noteParamSignature(params);
          },
          Qt::QueuedConnection);
    });
    return;
  }

  _portValuesSnapshot.clear();
  emit portValuesChanged();
  clearNodePreviews();
}

void PhGraphModel::noteParamSignature(uint64_t signature) {
  constexpr qint64 kParamRebuildMs = 250;
  if (signature == _paramSignature)
    return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (now - _paramRebuiltAt < kParamRebuildMs)
    return; // the next refresh asks again
  _paramRebuiltAt = now;
  _paramSignature = signature;
  refresh();
}

namespace {
// How many values the plot of a number remembers (one per refresh).
constexpr int kPlotPoints = 120;
} // namespace

void PhGraphModel::applyNodePreviews(
    std::vector<PhGraphPreviewSample> samples) {
  std::vector<PhShaderNodePreviews::Pin> pins;
  for (const auto &sample : samples)
    if (!sample.shaderPortId.empty())
      pins.push_back({sample.nodeId, sample.shaderPortId});
  _shaderPreviews->show(pins);
  for (auto &sample : samples)
    if (!sample.shaderPortId.empty())
      sample.image = _shaderPreviews->picture(sample.nodeId);

  QVariantMap previews;
  QHash<QString, const void *> published;
  QHash<QString, PreviewHistory> history;
  for (const auto &sample : samples) {
    const QString nodeId = QString::fromStdString(sample.nodeId);
    const QString portKey = QString::fromStdString(sample.port);
    const QString liveKey = previewKeyFor(_sceneId, sample.nodeId);

    // A pin with nothing on it this tick (a microphone or a camera between
    // deliveries) goes on showing what it showed last, rather than flashing
    // "No data" in between.
    if (sample.empty()) {
      const QVariantMap last = _nodePreviewsSnapshot.value(nodeId).toMap();
      if (last.value("portKey").toString() == portKey &&
          !last.value("kind").toString().isEmpty()) {
        previews[nodeId] = last;
        if (const auto it = _publishedPreviews.constFind(liveKey);
            it != _publishedPreviews.constEnd())
          published[liveKey] = it.value();
        if (const auto it = _previewHistory.constFind(nodeId);
            it != _previewHistory.constEnd())
          history[nodeId] = it.value();
        continue;
      }
    }

    QVariantMap entry;
    entry["portKey"] = portKey;
    entry["port"] = sample.portLabel;

    if (sample.image) {
      const auto it = _publishedPreviews.constFind(liveKey);
      if (it == _publishedPreviews.constEnd() ||
          it.value() != sample.image.get())
        PhLiveImageProvider::publish(liveKey, sample.image);
      published[liveKey] = sample.image.get();
      entry["kind"] = QStringLiteral("image");
      entry["source"] = PhLiveImageProvider::urlFor(liveKey);
      // How large a shader's is says nothing of the shader.
      entry["info"] = sample.shaderPortId.empty()
                          ? QStringLiteral("%1 × %2")
                                .arg(sample.image->width())
                                .arg(sample.image->height())
                          : QString();
    } else if (sample.peaks) {
      QVariantList peaks;
      peaks.reserve(static_cast<qsizetype>(sample.peaks->size()));
      for (float p : *sample.peaks)
        peaks.append(p);
      entry["kind"] = QStringLiteral("audio");
      entry["peaks"] = peaks;
      entry["columns"] = PhGraphAudioPreview::kColumns;
      entry["info"] = QStringLiteral("%1 s · %2 kHz · %3 ch")
                          .arg(PhGraphAudioPreview::kWindowSeconds)
                          .arg(sample.sampleRate / 1000.0, 0, 'g', 3)
                          .arg(sample.channels);
    } else if (sample.number) {
      // The plot builds on what came before, as long as the preview keeps
      // looking at the same pin.
      PreviewHistory h = _previewHistory.value(nodeId);
      if (h.port != sample.port)
        h = PreviewHistory{sample.port};
      const double v = *sample.number;
      // A value that has sat still for the whole strip draws the same flat
      // line again; leaving it alone spares the canvas a repaint per tick
      // while the scene is stopped.
      const bool same = !h.points.isEmpty() && h.points.last().toDouble() == v;
      h.steady = same ? h.steady + 1 : 0;
      if (h.steady < kPlotPoints) {
        h.points.append(v);
        if (h.points.size() > kPlotPoints)
          h.points.removeFirst();
      }
      double lo = v;
      double hi = v;
      for (const QVariant &p : std::as_const(h.points)) {
        lo = std::min(lo, p.toDouble());
        hi = std::max(hi, p.toDouble());
      }
      entry["kind"] = QStringLiteral("number");
      entry["values"] = h.points;
      entry["min"] = lo;
      entry["max"] = hi;
      entry["info"] = QString::number(v, 'g', 5);
      history[nodeId] = std::move(h);
    } else {
      entry["kind"] =
          sample.text.isEmpty() ? QString() : QStringLiteral("text");
      entry["text"] = sample.text;
    }
    previews[nodeId] = entry;
  }
  for (auto it = _publishedPreviews.constBegin();
       it != _publishedPreviews.constEnd(); ++it)
    if (!published.contains(it.key()))
      PhLiveImageProvider::unpublish(it.key());
  _publishedPreviews = std::move(published);
  _previewHistory = std::move(history);
  if (previews != _nodePreviewsSnapshot) {
    _nodePreviewsSnapshot = std::move(previews);
    emit nodePreviewsChanged();
  }
}

void PhGraphModel::clearNodePreviews() {
  for (auto it = _publishedPreviews.constBegin();
       it != _publishedPreviews.constEnd(); ++it)
    PhLiveImageProvider::unpublish(it.key());
  _publishedPreviews.clear();
  _previewHistory.clear();
  if (!_nodePreviewsSnapshot.isEmpty()) {
    _nodePreviewsSnapshot.clear();
    emit nodePreviewsChanged();
  }
}

void PhGraphModel::setPreviewNodes(const QStringList &ids) {
  std::vector<std::string> next;
  next.reserve(ids.size());
  for (const QString &id : ids)
    next.push_back(id.toStdString());
  _previewNodeIds = std::move(next);
}

void PhGraphModel::setSelectionModel(PhSelectionModel *selection) {
  if (_selection == selection)
    return;
  if (_selection)
    disconnect(_selection, nullptr, this, nullptr);
  _selection = selection;
  if (_selection) {
    connect(_selection, &PhSelectionModel::changed, this,
            &PhGraphModel::reflectSelection);
    connect(_selection, &PhSelectionModel::focusRequested, this,
            [this](const PhSelectionModel::Selection &sel) {
              if (sel.kind == PhSelectionModel::Kind::GraphNode &&
                  sel.sceneId == _sceneId)
                focusNode(QString::fromStdString(sel.activeId()));
            });
  }
}

void PhGraphModel::setSelection(const QStringList &ids,
                                const QString &activeId) {
  if (!_selection)
    return;
  if (_sceneId.empty()) {
    _selection->clear();
    return;
  }
  if (ids.isEmpty()) {
    // Empty canvas: pick the scene itself, mirroring the 2D viewport.
    _selection->selectSceneId(_sceneId);
    return;
  }

  std::vector<std::string> nodeIds;
  for (const QString &id : ids)
    nodeIds.push_back(id.toStdString());
  const std::string active = activeId.toStdString();
  const std::string sceneId = _sceneId;
  QPointer<PhGraphModel> guard(this);
  QPointer<PhSelectionModel> selection(_selection);
  runSceneTask(
      [guard, selection, sceneId, nodeIds, active](PhGraph &graph) {
        std::vector<std::string> found;
        for (const auto &id : nodeIds)
          if (graph.findNodeRecursive(id))
            found.push_back(id);
        if (!guard || !selection)
          return;
        QMetaObject::invokeMethod(
            guard,
            [selection, sceneId, found, active] {
              if (!selection)
                return;
              PhSelectionModel::Selection next{
                  PhSelectionModel::Kind::GraphNode, sceneId, {}};
              next.objects.apply(PhSelectOp::Replace, found);
              if (next.objects.contains(active))
                next.objects.apply(PhSelectOp::Add, std::span(&active, 1));
              if (next.objects.empty())
                selection->selectSceneId(sceneId);
              else
                selection->select(std::move(next));
            },
            Qt::QueuedConnection);
      },
      false);
}

void PhGraphModel::focusNode(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  QPointer<PhGraphModel> guard(this);
  runSceneTask(
      [guard, nodeId](PhGraph &scene) {
        auto *node = scene.findNodeRecursive(nodeId);
        if (!node)
          return;
        // Group path from the root down to the node's parent group.
        std::vector<std::string> path;
        for (auto *group = node->parent(); group; group = group->parent())
          path.push_back(group->id());
        std::reverse(path.begin(), path.end());
        if (!guard)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, nodeId, path]() {
              if (!guard)
                return;
              guard->_containerPath = path;
              guard->refresh();
              emit guard->nodeFocusRequested(QString::fromStdString(nodeId));
            },
            Qt::QueuedConnection);
      },
      false);
}

void PhGraphModel::reflectSelection(
    const PhSelectionModel::Selection &selection) {
  const QStringList mine = selectedNodeIds();
  _shaderView->setNode(mine.isEmpty() ? std::string() : selection.activeId());
  // Highlight only when the selected graph nodes live in this canvas's scene.
  emit selectionChanged(selectedNodeIds(),
                        selectedNodeIds().isEmpty()
                            ? QString()
                            : QString::fromStdString(selection.activeId()));
}

QStringList PhGraphModel::selectedNodeIds() const {
  QStringList ids;
  if (!_selection)
    return ids;
  const auto &selection = _selection->current();
  if (selection.kind != PhSelectionModel::Kind::GraphNode ||
      selection.sceneId != _sceneId)
    return ids;
  for (const auto &id : selection.objectIds())
    ids << QString::fromStdString(id);
  return ids;
}

QStringList PhGraphModel::nodesFor(const QString &id) const {
  const QStringList selected = selectedNodeIds();
  return selected.contains(id) ? selected : QStringList{id};
}

void PhGraphModel::showNodeMenu(const QString &id) {
  auto *widget = qobject_cast<QWidget *>(parent());
  // Popped up rather than exec'd: Delete, Cut, Group and the rest rebuild the
  // nodes, and a nested event loop would destroy the node whose click opened
  // the menu while its handler is still on the stack.
  auto *menuPtr = new QMenu(widget);
  menuPtr->setAttribute(Qt::WA_DeleteOnClose);
  QMenu &menu = *menuPtr;
  bool locked = false;
  bool isGroup = false;
  QVariantMap nodeMap;
  for (const auto &v : _nodesSnapshot) {
    const auto m = v.toMap();
    if (m.value("id").toString() == id) {
      nodeMap = m;
      locked = m.value("locked").toBool();
      isGroup = m.value("isGroup").toBool();
      break;
    }
  }

  // What is in another graph is looked at here, and changed there.
  if (const QString path = viewedPart(); !path.isEmpty()) {
    if (isGroup)
      menu.addAction(tr("Look Inside"), this, [this, id] { enterGroup(id); });
    menu.addAction(tr("Open Graph"), this,
                   [this, path] { emit graphOpenRequested(path); });
    menu.addAction(tr("Copy"), this, [this, id] { copyNodes(nodesFor(id)); });
    menu.popup(QCursor::pos());
    return;
  }

  // Interface anchors (Group Input / Group Output): their menu manages the
  // open group's interface pins. Input anchor exposes group inputs as its
  // output pins; output anchor exposes group outputs as its input pins.
  if (nodeMap.value("isAnchor").toBool()) {
    const bool output = nodeMap.value("anchorSide").toString() == "output";
    const QVariantList slotPorts = nodeMap.value("slotPorts").toList();
    QVariantList pins;
    for (const auto &pin :
         (output ? nodeMap.value("inputs") : nodeMap.value("outputs")).toList())
      if (slotPorts.contains(pin.toMap().value("id")))
        pins.append(pin);
    // A pulse does not pass into an item or out of one.
    const bool isEachEnd = nodeMap.value("isEachEnd").toBool();
    const int next = pins.size() + 1;
    const QString base = output ? QStringLiteral("out") : QStringLiteral("in");
    menu.addAction(output ? tr("Add Output") : tr("Add Input"), this,
                   [this, output, base, next] {
                     addGroupSlot(output, false, base + QString::number(next));
                   });
    if (!isEachEnd)
      menu.addAction(output ? tr("Add Exec Output") : tr("Add Exec Input"),
                     this, [this, output, next] {
                       addGroupSlot(output, true,
                                    QStringLiteral("exec") +
                                        QString::number(next));
                     });
    if (!pins.isEmpty()) {
      menu.addSeparator();
      const QStringList dataTypes = {
          "any",  "number", "string", "bool",   "json",     "asset", "node",
          "vec2", "vec3",   "image",  "tensor", "channels", "points"};
      for (const auto &pin : pins) {
        const auto pm = pin.toMap();
        const QString portId = pm.value("id").toString();
        const QString name = pm.value("name").toString();
        const QString dtype = pm.value("dataType").toString();
        const bool isExec = pm.value("kind").toString() == "exec";
        QMenu *pinMenu = menu.addMenu(name);
        pinMenu->addAction(
            tr("Rename…"), this, [this, widget, portId, name, dtype, isExec] {
              bool ok = false;
              const QString nn =
                  QInputDialog::getText(widget, tr("Rename Pin"), tr("Name:"),
                                        QLineEdit::Normal, name, &ok);
              if (ok && !nn.isEmpty())
                editGroupSlot(portId, nn, isExec ? "exec" : dtype, isExec);
            });
        // Type/kind menu: "exec" flips the pin to a trigger; a data type flips
        // it back to a data pin. A checkmark shows the current choice.
        QMenu *typeMenu = pinMenu->addMenu(tr("Type"));
        QAction *execAction = typeMenu->addAction(
            tr("exec (trigger)"), this, [this, portId, name] {
              editGroupSlot(portId, name, "exec", true);
            });
        execAction->setVisible(!isEachEnd);
        execAction->setCheckable(true);
        execAction->setChecked(isExec);
        typeMenu->addSeparator();
        for (const QString &t : dataTypes) {
          QAction *a = typeMenu->addAction(t, this, [this, portId, name, t] {
            editGroupSlot(portId, name, t, false);
          });
          a->setCheckable(true);
          a->setChecked(!isExec && dtype == t);
        }
        typeMenu->addSeparator();
        typeMenu->addAction(
            tr("Custom…"), this, [this, widget, portId, name, dtype] {
              bool ok = false;
              const QString ct =
                  QInputDialog::getText(widget, tr("Pin Type"), tr("Type:"),
                                        QLineEdit::Normal, dtype, &ok);
              if (ok && !ct.isEmpty())
                editGroupSlot(portId, name, ct, false);
            });
        pinMenu->addSeparator();
        pinMenu->addAction(tr("Remove"), this,
                           [this, portId] { removeGroupSlotForPort(portId); });
      }
    }
    menu.popup(QCursor::pos());
    return;
  }

  // Group the current multi-selection (falling back to just this node). Hidden
  // for anchors, which cannot be grouped.
  const QStringList groupSel = nodesFor(id);
  const bool isInside = !insideFamily().isEmpty();
  if (!isInside)
    menu.addAction(tr("Group Selection (%1)").arg(groupSel.size()), this,
                   [this, groupSel] { groupNodes(groupSel); });
  if (const QString path = scenePathOf(nodeMap.value("sceneAsset").toString());
      !path.isEmpty())
    menu.addAction(tr("Open Scene"), this,
                   [this, path] { emit graphOpenRequested(path); });

  if (isGroup && nodeMap.value("isSceneSet").toBool()) {
    // It is no group of the nodes around: nothing of it goes among them.
    menu.addAction(tr("Open Its Scenes"), this, [this, id] { enterGroup(id); });
    menu.addSeparator();
  } else if (isGroup) {
    const bool isPart = nodeMap.value("isPart").toBool();
    const bool isEach = nodeMap.value("isEach").toBool();
    const bool isMachine = nodeMap.value("isMachine").toBool();
    menu.addAction(isPart      ? tr("Look Inside")
                   : isEach    ? tr("Open For Each")
                   : isMachine ? tr("Open State Machine")
                               : tr("Enter Group"),
                   this, [this, id] { enterGroup(id); });
    if (isPart) {
      const QString path = nodeMap.value("partPath").toString();
      QAction *open = menu.addAction(tr("Open Graph"), this, [this, path] {
        emit graphOpenRequested(path);
      });
      QAction *unpack = menu.addAction(tr("Unpack to Group"), this,
                                       [this, id] { unpackGraph(id); });
      QAction *duplicate = menu.addAction(tr("Duplicate as New Graph"), this,
                                          [this, id] { duplicateGraph(id); });
      for (QAction *action : {open, unpack, duplicate})
        action->setEnabled(!path.isEmpty());
    } else if (isMachine) {
      // Its Graph Input and Output would be loose in this graph: no Ungroup.
      menu.addAction(tr("Extract as Graph"), this,
                     [this, id] { extractGraph(id); });
    } else if (!isEach) {
      // Started, what it is starts and ends: its nodes do not go on loose.
      const bool started = nodeMap.value("isStartable").toBool();
      QAction *ungroup =
          menu.addAction(tr("Ungroup"), this, [this, id] { ungroupNode(id); });
      ungroup->setEnabled(!started);
      if (graphFamily().isEmpty()) {
        QAction *each = menu.addAction(tr("Turn Into For Each"), this,
                                       [this, id] { turnIntoForEach(id); });
        each->setEnabled(!started);
      }
      menu.addAction(graphFamily().isEmpty() ? tr("Extract as Graph")
                                             : tr("Extract as Shader Function"),
                     this, [this, id] { extractGraph(id); });
    }
    menu.addSeparator();
  }
  // The script on this node, if it has one -- or the offer to write one. A
  // node kind that is not scriptable gets neither.
  const QString scriptClass = nodeMap.value("scriptClass").toString();
  if (!scriptClass.isEmpty() || nodeMap.value("scriptable").toBool()) {
    if (scriptClass.isEmpty()) {
      // The node's own kind is the base: a script extends what it already is.
      const QString type = nodeMap.value("type").toString();
      phAddNewScriptEntry(
          menu, tr("New Script"), {{nodeTypeLabel(type), type}},
          [this, id](const PhNewScript &made) {
            attachNodeScript(id, made.assetPath, made.className);
          },
          [this] { emit assetsChanged(); });
    } else {
      if (const QString asset = nodeMap.value("scriptAsset").toString();
          !asset.isEmpty())
        menu.addAction(tr("Edit Script"), this,
                       [asset] { PhEditor::instance().revealResource(asset); });
      QAction *reassign =
          menu.addAction(tr("Reassign Script..."), this,
                         [this, id] { reassignNodeScript(id); });
      reassign->setEnabled(!locked);
      QAction *remove = menu.addAction(tr("Remove Script"), this,
                                       [this, id] { removeNodeScript(id); });
      remove->setEnabled(!locked);
    }
    menu.addSeparator();
  }

  // How the node is drawn. The clicked node's state decides which way the
  // whole selection goes, so a mixed selection ends up all one way.
  const QStringList viewSel = nodesFor(id);
  const bool collapsed = nodeMap.value("collapsed").toBool();
  menu.addAction(collapsed ? tr("Expand") : tr("Collapse"), this,
                 [this, viewSel, collapsed] {
                   setNodesProperty(viewSel, "collapsed", !collapsed);
                 });
  const bool paramsShown = nodeMap.value("paramsVisible", true).toBool();
  QAction *paramsAction =
      menu.addAction(paramsShown ? tr("Hide Properties on Node")
                                 : tr("Show Properties on Node"),
                     this, [this, viewSel, paramsShown] {
                       setNodesProperty(viewSel, "paramsVisible", !paramsShown);
                     });
  paramsAction->setEnabled(!nodeMap.value("params").toList().isEmpty());
  const QVariantList previewPorts = nodeMap.value("previewPorts").toList();
  if (!previewPorts.isEmpty()) {
    const bool previewShown = nodeMap.value("previewVisible").toBool();
    menu.addAction(previewShown ? tr("Hide Preview") : tr("Show Preview"), this,
                   [this, viewSel, previewShown] {
                     setNodesProperty(viewSel, "previewVisible", !previewShown);
                   });
    if (previewPorts.size() > 1) {
      QMenu *pins = menu.addMenu(tr("Preview Pin"));
      addPreviewPortActions(*pins, id, nodeMap);
    }
  }
  menu.addSeparator();

  // Nothing in a graph that is made into a shader is run.
  if (graphFamily().isEmpty() && !isInside)
    menu.addAction(tr("Execute Node"), this, [this, id] { executeNode(id); });
  // A graph's node again, the others giving what they gave in the run
  // shown: to try an edit to it without the event coming again.
  if (_runView->available() &&
      !_runView->shown().value("isInstance").toBool()) {
    const QVariantMap shown = _runView->shown();
    const QString runId = shown.value("id").toString();
    const QString state = shown.value("state").toString();
    QAction *again =
        menu.addAction(tr("Run From Here"), this,
                       [this, id, runId] { runFromNode(id, runId); });
    again->setEnabled(!runId.isEmpty() && state != u"running" &&
                      state != u"queued");
  }
  menu.addAction(locked ? tr("Unlock") : tr("Lock"), this, [this, id, locked] {
    const std::string nodeId = id.toStdString();
    applyGraphPropertyEdit(
        [nodeId, locked](PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
          auto *node = scene.findNodeRecursive(nodeId);
          if (!node)
            return std::nullopt;
          return PhScenePropertyEdit{PhRef<PhObject>(node), "locked",
                                     PhVariant(!locked)};
        });
  });
  const QStringList editSel = nodesFor(id);
  menu.addAction(tr("Duplicate"), this,
                 [this, editSel] { duplicateNodes(editSel); });
  menu.addAction(tr("Copy"), this, [this, editSel] { copyNodes(editSel); });
  QAction *cut =
      menu.addAction(tr("Cut"), this, [this, editSel] { cutNodes(editSel); });
  cut->setEnabled(!locked);
  QAction *del = menu.addAction(
      editSel.size() > 1 ? tr("Delete Nodes (%1)").arg(editSel.size())
                         : tr("Delete Node"),
      this, [this, editSel] { removeNodes(editSel); });
  del->setEnabled(!locked);
  menu.popup(QCursor::pos());
}

void PhGraphModel::addPreviewPortActions(QMenu &menu, const QString &id,
                                         const QVariantMap &node) {
  const QString shown = node.value("previewPort").toString();
  for (const QVariant &v : node.value("previewPorts").toList()) {
    const QVariantMap port = v.toMap();
    const QString key = port.value("key").toString();
    QAction *action =
        menu.addAction(port.value("label").toString(), this, [this, id, key] {
          setNodeProperty(id, "previewPort", key);
        });
    action->setCheckable(true);
    action->setChecked(key == shown);
  }
}

void PhGraphModel::showWireMenu(const QString &id) {
  for (const QVariant &each : std::as_const(_connectionsSnapshot)) {
    const QVariantMap wire = each.toMap();
    if (wire.value("id").toString() != id || !wire.contains("sync"))
      continue;
    auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const int now = wire.value("sync").toInt();
    for (const auto &[sync, label] :
         {std::pair{PhSceneWireSync::Auto, tr("Wait Where It Helps (Auto)")},
          std::pair{PhSceneWireSync::Wait, tr("Wait for the Picture")},
          std::pair{PhSceneWireSync::Latest, tr("Take the Latest Picture")}}) {
      const int value = static_cast<int>(sync);
      QAction *action = menu->addAction(
          label, this, [this, id, value] { setWireSync(id, value); });
      action->setCheckable(true);
      action->setChecked(value == now);
    }
    menu->addSeparator();
    menu->addAction(tr("Remove Wire"), this,
                    [this, id] { removeConnection(id); });
    menu->popup(QCursor::pos());
    return;
  }
}

void PhGraphModel::setWireSync(const QString &id, int sync) {
  if (sync < static_cast<int>(PhSceneWireSync::Auto) ||
      sync > static_cast<int>(PhSceneWireSync::Latest))
    return;
  applyGraphPropertyEdit(
      [id = id.toStdString(), groupId = currentGroupId().toStdString(),
       sync = static_cast<PhSceneWireSync>(sync)](
          PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        auto *container = scene.containerForGroup(groupId);
        if (!container)
          return std::nullopt;
        for (auto *wire : container->connections()) {
          PhGraphPort *to = wire->id() == id ? wire->toPort() : nullptr;
          auto *node =
              dynamic_cast<PhFlowSceneNode *>(to ? to->node() : nullptr);
          if (!node || node->isLockedInHierarchy())
            continue;
          auto pins =
              std::make_shared<std::vector<PhFlowScenePin>>(node->pins());
          for (PhFlowScenePin &pin : *pins)
            if (pin.kind == PhScenePinKind::Input && pin.name == to->name())
              pin.sync = sync;
          return PhScenePropertyEdit{PhRef<PhObject>(node), "pins",
                                     PhVariant(pins)};
        }
        return std::nullopt;
      });
}

QString PhGraphModel::scenePathOf(const QString &asset) const {
  const auto *director = PhEditor::engine().findSubsystem<PhSceneDirector>();
  const auto found = director && !asset.isEmpty()
                         ? director->findSceneAsset(asset.toStdString())
                         : std::nullopt;
  return found ? QString::fromStdString(found->path) : QString();
}

void PhGraphModel::showPreviewPortMenu(const QString &id) {
  for (const auto &v : _nodesSnapshot) {
    const auto node = v.toMap();
    if (node.value("id").toString() != id)
      continue;
    // Popped up, not exec'd: picking a pin rebuilds the node that opened it.
    auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    addPreviewPortActions(*menu, id, node);
    menu->popup(QCursor::pos());
    return;
  }
}

void PhGraphModel::attachNodeScript(const QString &nodeId,
                                    const QString &assetPath,
                                    const QString &className) {
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      PhEditor::engine().getSubsystem<PhAssetServer>().openAsset(
          assetPath.toStdString()));
  if (!script || nodeId.isEmpty())
    return;
  assignNodeScript(nodeId.toStdString(), std::move(script),
                   className.toStdString());
  phOpenMadeAsset(assetPath);
}

void PhGraphModel::assignNodeScript(const std::string &id,
                                    std::shared_ptr<PhScriptResource> script,
                                    const std::string &className) {
  runSceneTask([id, script, className](PhGraph &) {
    PhObject *object = PhObjectRegistry::find(id).get();
    if (!object)
      return;
    // The values authored against the old class stay: they are the object's
    // data, not the class's, so a class with the same members finds them.
    PhScriptHost &host = PhScriptHost::ensure(*object);
    host.setScriptAsset(PhRef<PhScriptResource>(script));
    host.setScriptClass(className);
    object->reloadScript();
  });
}

void PhGraphModel::reassignNodeScript(const QString &nodeId) {
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();
  if (nodeId.isEmpty())
    return;

  const QString assetsRoot =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
  const QString chosen = PhEditor::instance().pickPath(
      QStringLiteral("open"), tr("Reassign Script"), tr("Scripts (*.py *.cs)"),
      assetsRoot);
  if (chosen.isEmpty())
    return;

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets.openAsset(chosen.toStdString()));
  const std::vector<PhScriptClass> classes =
      script ? scripting.classesOfScript(script) : std::vector<PhScriptClass>{};
  if (classes.empty()) {
    PhEditor::instance().warn(
        tr("Reassign Script"),
        tr("That script declares no class the engine can host."));
    return;
  }

  // Which class, when the file publishes more than one. Asked rather than
  // guessed, the same way a drop asks.
  std::string className = classes.front().name;
  if (classes.size() > 1) {
    QMenu menu(qobject_cast<QWidget *>(parent()));
    for (const PhScriptClass &cls : classes)
      menu.addAction(QString::fromStdString(cls.name));
    QAction *picked = menu.exec(QCursor::pos());
    if (!picked)
      return;
    className = picked->text().toStdString();
  }

  assignNodeScript(nodeId.toStdString(), std::move(script), className);
}

void PhGraphModel::removeNodeScript(const QString &nodeId) {
  const std::string id = nodeId.toStdString();
  if (id.empty())
    return;
  runSceneTask([id](PhGraph &) {
    PhObject *object = PhObjectRegistry::find(id).get();
    if (!object)
      return;
    // The source, not just the instance: the node goes back to being an
    // ordinary one of its own kind, and its pins go with the class.
    PhScriptHost &host = PhScriptHost::ensure(*object);
    host.setScriptSource({});
    host.unload();
  });
}

void PhGraphModel::showAddMenu(qreal worldX, qreal worldY) {
  auto *widget = qobject_cast<QWidget *>(parent());
  QMenu menu(widget);

  if (const QString path = viewedPart(); !path.isEmpty()) {
    menu.addAction(tr("Open Graph"), this,
                   [this, path] { emit graphOpenRequested(path); });
    menu.exec(QCursor::pos());
    return;
  }

  // Group the current selection, if any, from the canvas background too.
  const bool isInside = !insideFamily().isEmpty();
  const bool plays = graphFamily().isEmpty() && !isInside;
  if (const QStringList sel = selectedNodeIds(); !sel.isEmpty() && !isInside)
    menu.addAction(tr("Group Selection (%1)").arg(sel.size()), this,
                   [this, sel] { groupNodes(sel); });
  if (PhSelectionEdits(_selection).canPaste(_sceneId))
    menu.addAction(tr("Paste"), this, [this] { pasteNodes(); });
  if (!menu.isEmpty())
    menu.addSeparator();

  // Group node types into submenus by their reflected "category" metadata
  // (nodes/plugins self-declare via PhMeta::Category, inheriting a
  // base's grouping when they declare none). Uncategorized types fall into
  // "Other".
  std::map<QString, QStringList> byCategory;
  for (const QString &type : nodeCatalog()) {
    const PhTypeInfo *info = PhTypeRegistry::findType(type.toStdString());
    const std::string category =
        info ? info->inheritedMeta(PhMeta::Category) : "";
    byCategory[category.empty() ? QStringLiteral("Other")
                                : QString::fromStdString(category)]
        .append(type);
  }

  // A script class *is* a node kind, and PhScriptType files every one of them
  // under "Script" -- so that submenu is both where the ones already written
  // appear and where someone goes to write another. The entry that writes one
  // sits at the top of it for that reason: at the bottom of the outer menu it
  // read as yet another kind of node beside the user's own classes.
  //
  // Listed even when the project has no script node yet, because that is
  // exactly when someone is looking for how to make the first one.
  static const QString kScriptCategory = QStringLiteral("Script");
  if (plays)
    byCategory[kScriptCategory];
  static const QString kGraphCategory = QStringLiteral("Graph");

  // Render alphabetically, but keep the catch-all "Other" submenu last.
  auto appendCategory = [&](const QString &category, QStringList types) {
    std::sort(
        types.begin(), types.end(), [](const QString &a, const QString &b) {
          return nodeTypeLabel(a).localeAwareCompare(nodeTypeLabel(b)) < 0;
        });
    QMenu *sub = menu.addMenu(category);
    if (category == kScriptCategory) {
      // Every node kind a script may extend, not just the plain one: an async
      // node is written the same way and there was no way to make one.
      phAddNewScriptEntry(
          *sub, tr("New Script Node"),
          phScriptBaseOptions(QStringLiteral("GraphNode")),
          [this, worldX, worldY](const PhNewScript &script) {
            // The class the file declared is the node kind. Nothing to add when
            // the template did not compile: the asset is there with the error
            // on it, and a node of a type that does not exist cannot be built.
            if (!script.className.isEmpty())
              addNode(script.className, worldX, worldY);
          },
          [this] { emit assetsChanged(); });
      if (!types.isEmpty())
        sub->addSeparator();
    }
    for (const QString &type : types)
      sub->addAction(nodeTypeLabel(type), this, [this, type, worldX, worldY] {
        addNode(type, worldX, worldY);
      });
    // The project's own graphs, each a node of this one.
    if (category == kGraphCategory && !isInside) {
      const auto graphs = projectGraphs();
      if (!graphs.isEmpty())
        sub->addSection(tr("This Project"));
      for (const auto &[name, path] : graphs)
        sub->addAction(name, this, [this, path, worldX, worldY] {
          addGraphs({path}, worldX, worldY);
        });
    }
  };

  for (auto &[category, types] : byCategory)
    if (category != QStringLiteral("Other"))
      appendCategory(category, types);
  if (auto it = byCategory.find(QStringLiteral("Other"));
      it != byCategory.end())
    appendCategory(it->first, it->second);

  menu.exec(QCursor::pos());
}

namespace {
QVariantList portList(const std::vector<PhGraphPort *> &ports) {
  QVariantList out;
  for (auto *p : ports) {
    QVariantMap m;
    m["id"] = QString::fromStdString(p->id());
    m["name"] = QString::fromStdString(p->name());
    m["dataType"] = QString::fromStdString(p->dataType());
    m["kind"] = p->isExec() ? QStringLiteral("exec") : QStringLiteral("data");
    m["value"] = phPortValueText(p->value());
    out.append(m);
  }
  return out;
}

// How much a pin's value says when it is shown under the node: a picture or a
// sound first, then a number to plot, then anything else as text.
int previewRank(const PhGraphPort &port) {
  const std::string &type = port.dataType();
  if (type == "image")
    return 0;
  if (type == "audio")
    return 1;
  if (type == "number" || type == "channels" || type == "bool")
    return 2;
  return 3;
}

bool isInPart(const PhGraphNode &node) {
  for (const auto *group = node.parent(); group; group = group->parent())
    if (dynamic_cast<const PhGraphPartNode *>(group))
      return true;
  return false;
}

// The pins a preview can show: every data pin, outputs before inputs. An
// input is worth seeing too -- what an audio out is being fed.
//
// A shader graph's are drawn from the graph's model (PhShaderNodePreviews):
// what a node makes, where that is a picture and the model has the node.
std::vector<PhGraphPort *> previewCandidates(const PhGraphNode &node) {
  std::vector<PhGraphPort *> out;
  if (!node.isPlayed() &&
      (node.graph()->family() == PhParticleGraphResource::kFamily ||
       isInPart(node)))
    return out;
  // Those are no shader's: the view beside the canvas shows them.
  if (dynamic_cast<const PhGeometryNode *>(&node) ||
      dynamic_cast<const PhGeometryNumberNode *>(&node))
    return out;
  for (auto *p : node.outputs())
    if (p && !p->isExec())
      out.push_back(p);
  if (!node.isPlayed())
    return out;
  for (auto *p : node.inputs())
    if (p && !p->isExec())
      out.push_back(p);
  return out;
}

// How PhGraphNode::previewPort names a pin: an output by its name, an input
// as "in:<name>", since a node may have one of each by the same name.
std::string previewKeyOf(const PhGraphPort &port) {
  return port.isInput() ? "in:" + port.name() : port.name();
}

QString previewLabelOf(const PhGraphPort &port) {
  const QString name = QString::fromStdString(port.name());
  return port.isInput() ? QObject::tr("%1 (in)").arg(name) : name;
}

// The pin a node's preview shows: the one it names, else the most telling of
// its candidates -- a picture or a sound before a number, and among equals
// what the node makes before what it is given.
PhGraphPort *previewPortOf(const PhGraphNode &node) {
  const auto candidates = previewCandidates(node);
  if (!node.previewPort().empty())
    for (auto *p : candidates)
      if (previewKeyOf(*p) == node.previewPort())
        return p;
  PhGraphPort *best = nullptr;
  for (auto *p : candidates)
    if (!best || previewRank(*p) < previewRank(*best))
      best = p;
  return best;
}

bool hasExecOutput(const PhGraphNode &node) {
  for (auto *port : node.outputs())
    if (port && port->isExec())
      return true;
  return false;
}

QString executionPolicyName(PhGraphExecutionPolicy policy) {
  switch (policy) {
  case PhGraphExecutionPolicy::EveryFrame:
    return QStringLiteral("everyFrame");
  case PhGraphExecutionPolicy::OnInputChanged:
    return QStringLiteral("onInputChanged");
  case PhGraphExecutionPolicy::OnExecute:
    return QStringLiteral("onExecute");
  case PhGraphExecutionPolicy::Manual:
    return QStringLiteral("manual");
  }
  return QStringLiteral("everyFrame");
}

QString asyncTriggerPolicyName(PhAsyncTriggerPolicy policy) {
  switch (policy) {
  case PhAsyncTriggerPolicy::IgnoreWhileRunning:
    return QStringLiteral("ignoreWhileRunning");
  case PhAsyncTriggerPolicy::RunAfterFinish:
    return QStringLiteral("runAfterFinish");
  }
  return QStringLiteral("runAfterFinish");
}

// The node body's rows: the same rows the property panel shows for this node
// (one builder, so the two cannot drift apart), less those nothing can set.
QVariantList nodeParams(PhGraphNode *node) {
  QVariantList out;
  for (const QVariant &row : phGraphNodeProperties(node))
    if (!row.toMap().value("readonly").toBool())
      out.append(row);
  return out;
}

// Friendly type label from a reflected node type name: drop the "Ph" prefix and
// "Node" suffix, then split camelCase into words (PhSetPropertyNode -> "Set
// Property"). Used as a subtitle so a renamed node still shows its kind. A
// type whose name a split cannot spell ("OpenAI Voice", "VOICEVOX CORE
// Voice") says it with its own `label` type meta (not a base's).
QString nodeTypeLabel(const QString &typeName) {
  if (const PhTypeInfo *type = PhTypeRegistry::findType(typeName.toStdString()))
    if (const std::string label = type->meta(PhMeta::Label); !label.empty())
      return QString::fromStdString(label);
  QString s = phReflectedTypeName(typeName);
  if (s.endsWith("Node"))
    s.chop(4);
  QString out;
  for (int i = 0; i < s.size(); ++i) {
    if (i > 0 && s[i].isUpper() && !s[i - 1].isUpper())
      out += ' ';
    out += s[i];
  }
  return out;
}

QVariantList buildNodeSnapshot(PhGraphContainer &container) {
  QVariantList out;
  for (auto *n : container.nodes()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(n->id());
    m["name"] = QString::fromStdString(n->name());
    if (auto *ti = n->typeInfo()) {
      const QString type = QString::fromStdString(ti->name());
      m["type"] = type;
      m["typeLabel"] = nodeTypeLabel(type);
    }

    // A node whose class is gone -- its script asset was deleted, or the file
    // stopped compiling. It keeps its place and its wires so that undoing the
    // delete brings it back whole, which only works if the canvas says the node
    // is broken rather than drawing it as an ordinary empty one.
    const PhScriptHost *host = PhScriptHost::find(*n);
    m["scriptMissing"] = host && host->scriptMissing();
    // What the node runs, and the asset its menu opens.
    m["scriptClass"] =
        host && !host->scriptSource().empty()
            ? QString::fromStdString(host->scriptClassName().empty()
                                         ? host->scriptClass()
                                         : host->scriptClassName())
            : QString();
    const auto *scriptAsset = host ? host->scriptSource().asset.get() : nullptr;
    m["scriptAsset"] =
        scriptAsset ? QString::fromStdString(scriptAsset->id()) : QString();
    // Whether a script could be put on it at all: only a node kind scripts are
    // allowed to extend, which a native kind (MathNode) is not.
    m["scriptable"] =
        n->typeInfo() && PhScriptType::isAllowedBase(n->typeInfo()->name());
    if (host && host->scriptMissing()) {
      const QString wanted = QString::fromStdString(host->scriptClass());
      m["typeLabel"] = wanted.isEmpty()
                           ? QObject::tr("Missing script")
                           : QObject::tr("Missing script: %1").arg(wanted);
      m["scriptDiagnostic"] = QString::fromStdString(host->scriptDiagnostic());
    } else {
      m["scriptDiagnostic"] = QString();
    }
    // Group / interface-anchor flags let the canvas render a descend
    // affordance and pin the anchors to the view edges.
    m["isGroup"] = dynamic_cast<PhContainerNode *>(n) != nullptr;
    const auto *comment = dynamic_cast<PhCommentNode *>(n);
    m["isComment"] = comment != nullptr;
    m["comment"] =
        comment ? QString::fromStdString(comment->text()) : QString();
    const auto *part = dynamic_cast<PhGraphPartNode *>(n);
    m["isPart"] = part != nullptr;
    m["partPath"] = part ? partPathOf(*part) : QString();
    const auto *machine = dynamic_cast<PhStateMachineNode *>(n);
    m["isMachine"] = machine != nullptr;
    // What is started has no life of its own as a group: it starts and ends.
    const auto *started = dynamic_cast<PhStartableNode *>(n);
    m["isStartable"] = started && started->runsApart();
    const auto *each = dynamic_cast<PhForEachNode *>(n);
    m["isEach"] = each != nullptr;
    m["isSceneSet"] = dynamic_cast<PhSceneSetNode *>(n) != nullptr;
    if (const auto *scene = dynamic_cast<PhFlowSceneNode *>(n))
      addScenePins(*scene, m);
    const PhDiagnostic status = statusOf(*n);
    m["problem"] = status.severity == PhSeverity::Error ||
                           status.severity == PhSeverity::Warning
                       ? QString::fromStdString(status.message)
                       : QString();
    // A node whose plugin is off for the project or not installed stands in
    // with its wires and does nothing. Drawn like any other, it reads as a node
    // that has quietly stopped working.
    if (const auto *absent = dynamic_cast<const PhAbsentGraphNode *>(n)) {
      const QString type = QString::fromStdString(absent->absentType());
      const auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>();
      const QString plugin =
          plugins ? QString::fromStdString(
                        plugins->pluginForType(type.toStdString()))
                  : QString();
      m["typeLabel"] = plugin.isEmpty()
                           ? QObject::tr("Missing plugin")
                           : QObject::tr("Missing plugin: %1").arg(plugin);
      m["problem"] =
          plugin.isEmpty()
              ? QObject::tr("No plugin on this machine makes %1, the kind of "
                            "node this was saved as. It does nothing, and "
                            "keeps its wires and values as saved.")
                    .arg(type)
              : QObject::tr("%1 makes this node and is not on in this "
                            "project. Turn it on in Settings > Plugins to "
                            "bring it back; until then the node does nothing, "
                            "and keeps its wires and values as saved.")
                    .arg(plugin);
    }
    if (auto *anchor = dynamic_cast<PhGraphInterfaceNode *>(n)) {
      m["isAnchor"] = true;
      m["typeLabel"] = QString(); // its name says it
      // The ends of a For Each have pins of their own beside the interface's.
      const auto *group = n->parent();
      m["isEachEnd"] = dynamic_cast<const PhForEachNode *>(group) != nullptr;
      QVariantList slotPorts;
      if (group)
        for (const auto &slot : group->interfaceSlots())
          slotPorts.append(QString::fromStdString(slot.proxyPortId));
      m["slotPorts"] = slotPorts;
      m["anchorSide"] = anchor->isOutputSide() ? QStringLiteral("output")
                                               : QStringLiteral("input");
    } else {
      m["isAnchor"] = false;
    }
    m["x"] = n->position().x();
    m["y"] = n->position().y();
    m["width"] = n->width();
    m["collapsed"] = n->collapsed();
    m["paramsVisible"] = n->paramsVisible();
    m["previewVisible"] = n->previewVisible();
    QVariantList previewPorts;
    for (auto *p : previewCandidates(*n))
      previewPorts.append(
          QVariantMap{{"key", QString::fromStdString(previewKeyOf(*p))},
                      {"label", previewLabelOf(*p)}});
    m["previewPorts"] = previewPorts;
    auto *shown = previewPortOf(*n);
    m["previewPort"] =
        shown ? QString::fromStdString(previewKeyOf(*shown)) : QString();
    m["locked"] = n->isLockedInHierarchy();
    m["inputs"] = portList(n->inputs());
    m["outputs"] = portList(n->outputs());
    // One with an end runs when it is started, not as its wires change.
    const bool startable = each || m["isStartable"].toBool();
    m["startable"] = startable;
    m["executionPolicy"] = executionPolicyName(
        startable ? PhGraphExecutionPolicy::OnExecute : n->executionPolicy());
    m["manualTrigger"] =
        n->executionPolicy() == PhGraphExecutionPolicy::Manual &&
        hasExecOutput(*n);
    if (auto *asyncNode = dynamic_cast<PhAsyncGraphNode *>(n)) {
      m["asyncNode"] = true;
      m["asyncRunning"] = asyncNode->running();
      m["asyncDeferredTriggerPending"] = asyncNode->deferredTriggerPending();
      m["asyncTriggerPolicy"] =
          asyncTriggerPolicyName(asyncNode->triggerPolicy());
    } else {
      m["asyncNode"] = false;
      m["asyncRunning"] = false;
      m["asyncDeferredTriggerPending"] = false;
      m["asyncTriggerPolicy"] = QString();
    }
    m["params"] = nodeParams(n);
    out.append(m);
  }
  return out;
}

// The nodes and their property revisions, folded: changes when a property
// does, however it was changed, and when a graph shown as a part is made again
// from its file.
// What the compiler has against a node, as the node's own problem: drawn as a
// node that cannot do what it is for.
// Of a node in a group, the group's too: what is seen while it is closed.
void showShaderIssues(const std::vector<PhShaderGraphIssue> &issues,
                      PhGraph &graph, QVariantList &nodes) {
  for (const PhShaderGraphIssue &issue : issues) {
    std::map<QString, QString> said;
    QString message = QString::fromStdString(issue.message);
    said[QString::fromStdString(issue.node)] = message;
    if (const PhGraphNode *node = graph.findNodeRecursive(issue.node))
      for (; node->parent(); node = node->parent()) {
        message = QString::fromStdString(node->name()) + ": " + message;
        said[QString::fromStdString(node->parent()->id())] = message;
      }
    for (QVariant &node : nodes) {
      QVariantMap m = node.toMap();
      const auto found = said.find(m.value("id").toString());
      if (found == said.end() || !m.value("problem").toString().isEmpty())
        continue;
      m["problem"] = found->second;
      node = m;
    }
  }
}

uint64_t paramSignature(PhGraphScene &scene, PhGraphContainer &container) {
  uint64_t signature = 1469598103934665603ull;
  // A shader graph compiled, or did not: its nodes say which.
  if (dynamic_cast<PhCompiledGraphResource *>(scene.editedResource().get()))
    signature =
        (signature ^ scene.editedResource()->version()) * 1099511628211ull;
  for (auto *n : container.nodes())
    signature = (signature ^ std::hash<std::string>{}(n->id()) ^
                 n->propertyRevision()) *
                1099511628211ull;
  return signature;
}

// How far what goes on in it is, 0 to 1; 1 for one that does not say.
double progressOf(const PhContainerNode &group) {
  if (const auto *each = dynamic_cast<const PhForEachNode *>(&group))
    return each->total() > 0 ? static_cast<double>(each->finished()) /
                                   static_cast<double>(each->total())
                             : 1.0;
  const auto *said = group.findOutput("progress");
  return said && said->value().isNumeric()
             ? std::clamp(said->value().toReal(), 0.0, 1.0)
             : 1.0;
}

QVariantMap buildPortValuesSnapshot(PhGraphContainer &container) {
  QVariantMap out;
  for (auto *n : container.nodes()) {
    for (auto *p : n->allPorts()) {
      const QString v = phPortValueText(p->value());
      if (!v.isEmpty())
        out[QString::fromStdString(p->id())] = v;
    }
    if (const auto *group = dynamic_cast<PhContainerNode *>(n);
        group && group->isGoing())
      out[QString::fromStdString(n->id())] = progressOf(*group);
  }
  return out;
}

PhPreviewSamples buildPreviewSamples(PhGraph &graph,
                                     PhGraphContainer &container,
                                     const std::vector<std::string> &nodeIds) {
  PhPreviewSamples out;
  for (const auto &id : nodeIds) {
    auto *n = container.findNode(id);
    if (!n || !n->previewVisible())
      continue;
    PhGraphPreviewSample sample;
    sample.nodeId = id;
    if (auto *port = previewPortOf(*n)) {
      sample.port = previewKeyOf(*port);
      sample.portLabel = previewLabelOf(*port);
      if (!n->isPlayed()) {
        sample.shaderPortId = port->id();
        out.push_back(std::move(sample));
        continue;
      }
      const PhVariant &v = port->value();
      // A sound is shown from what the scene recorded of it, not from the
      // block on the pin now: that is one tick of it, and often none.
      // A block the scene has not recorded yet shows from the next tick on.
      if (const auto *wave = graph.audioPreview(port->id())) {
        sample.peaks = wave->peaks();
        sample.sampleRate = wave->sampleRate();
        sample.channels = wave->channels();
      } else if (auto image = v.getAs<PhImage>(); image && image->isValid()) {
        sample.image = std::move(image);
      } else if (v.isBool()) {
        sample.number = v.toBool() ? 1.0 : 0.0;
      } else if (v.isNumeric()) {
        sample.number = v.toDouble();
      } else if (!v.getAs<PhAudioBuffer>()) {
        sample.text = phPortValueText(v);
      }
    }
    out.push_back(std::move(sample));
  }
  return out;
}

QVariantList buildConnectionSnapshot(PhGraphContainer &container) {
  QVariantList out;
  for (auto *c : container.connections()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(c->id());
    m["from"] = QString::fromStdString(c->fromPortId());
    m["to"] = QString::fromStdString(c->toPortId());
    QVariantList points;
    for (const PhVector2f &point : c->points())
      points.append(QVariantMap{{"x", point.x()}, {"y", point.y()}});
    m["points"] = points;
    // Of a wire from scene to scene: what was chosen of waiting for it.
    if (const auto *scene = dynamic_cast<PhFlowSceneNode *>(
            c->toPort() ? c->toPort()->node() : nullptr))
      m["sync"] = static_cast<int>(scene->syncOf(c->toPort()->name()));
    out.append(m);
  }
  return out;
}
} // namespace

QVariantList PhGraphModel::breadcrumb() const { return _breadcrumbSnapshot; }

QString PhGraphModel::currentGroupId() const {
  return _containerPath.empty() ? QString()
                                : QString::fromStdString(_containerPath.back());
}

void PhGraphModel::enterGroup(const QString &id) {
  if (id.isEmpty() || !hasCurrentGraphScene())
    return;
  const std::string groupId = id.toStdString();
  const std::string currentId = currentGroupId().toStdString();
  // Verify the target really is a group in the current view before descending.
  QPointer<PhGraphModel> guard(this);
  runSceneTask(
      [guard, groupId, currentId](PhGraph &scene) {
        auto *container = scene.containerForGroup(currentId);
        const bool isGroup = container && dynamic_cast<PhContainerNode *>(
                                              container->findNode(groupId));
        if (!isGroup || !guard)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, groupId] {
              if (!guard)
                return;
              guard->_containerPath.push_back(groupId);
              guard->refresh();
            },
            Qt::QueuedConnection);
      },
      false);
}

void PhGraphModel::exitToDepth(int depth) {
  if (depth < 0)
    depth = 0;
  if (static_cast<size_t>(depth) >= _containerPath.size())
    return;
  _containerPath.resize(static_cast<size_t>(depth));
  refresh();
}

void PhGraphModel::groupNodes(const QStringList &ids) {
  if (ids.isEmpty() || !hasCurrentGraphScene() || !_cs)
    return;
  std::vector<std::string> nodeIds;
  nodeIds.reserve(ids.size());
  for (const QString &id : ids)
    nodeIds.push_back(id.toStdString());
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, groupId, nodeIds](PhGraph &scene) {
        cs->execute(
            std::make_unique<PhGroupNodesCommand>(&scene, groupId, nodeIds));
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::ungroupNode(const QString &id) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const std::string containerId = currentGroupId().toStdString();
  const std::string targetId = id.toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, containerId, targetId](PhGraph &scene) {
        auto *container = scene.containerForGroup(containerId);
        if (!container ||
            !dynamic_cast<PhContainerNode *>(container->findNode(targetId)))
          return;
        cs->execute(std::make_unique<PhUngroupNodesCommand>(&scene, containerId,
                                                            targetId));
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::addGroupSlot(bool output, bool exec, const QString &name) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const std::string groupId = currentGroupId().toStdString();
  if (groupId.empty())
    return; // slots belong to the open group; nothing to add at the root
  const PhGraphPortDirection direction =
      output ? PhGraphPortDirection::Output : PhGraphPortDirection::Input;
  const PhGraphPortKind kind =
      exec ? PhGraphPortKind::Exec : PhGraphPortKind::Data;
  const std::string slotName = name.toStdString();
  const std::string dataType = exec ? "exec" : "any";
  const bool synchronized = runSceneTask(
      [cs = _cs, groupId, direction, slotName, dataType, kind](PhGraph &scene) {
        cs->execute(std::make_unique<PhAddGroupSlotCommand>(
            &scene, groupId, direction, slotName, dataType, kind));
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::editGroupSlot(const QString &portId, const QString &name,
                                 const QString &dataType, bool exec) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const std::string groupId = currentGroupId().toStdString();
  if (groupId.empty())
    return;
  const std::string pid = portId.toStdString();
  const std::string newName = name.toStdString();
  const std::string newType = dataType.toStdString();
  const PhGraphPortKind kind =
      exec ? PhGraphPortKind::Exec : PhGraphPortKind::Data;
  const bool synchronized = runSceneTask(
      [cs = _cs, groupId, pid, newName, newType, kind](PhGraph &scene) {
        auto *group =
            dynamic_cast<PhContainerNode *>(scene.findNodeRecursive(groupId));
        if (!group)
          return;
        const auto *slot = group->slotForPort(pid);
        if (!slot)
          return;
        cs->execute(std::make_unique<PhEditGroupSlotCommand>(
            &scene, groupId, slot->id, newName, newType, kind));
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::removeGroupSlotForPort(const QString &portId) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const std::string groupId = currentGroupId().toStdString();
  if (groupId.empty())
    return;
  const std::string pid = portId.toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, groupId, pid](PhGraph &scene) {
        auto *group =
            dynamic_cast<PhContainerNode *>(scene.findNodeRecursive(groupId));
        if (!group)
          return;
        const auto *slot = group->slotForPort(pid);
        if (!slot)
          return;
        cs->execute(std::make_unique<PhRemoveGroupSlotCommand>(&scene, groupId,
                                                               slot->id));
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::selectNew() {
  std::unordered_set<std::string> known;
  for (const auto &node : _nodesSnapshot)
    known.insert(node.toMap().value("id").toString().toStdString());
  QPointer<PhGraphModel> guard(this);
  runSceneTask(
      [guard, known = std::move(known),
       groupId = currentGroupId().toStdString()](PhGraph &scene) {
        const auto *container = scene.containerForGroup(groupId);
        QStringList made;
        if (container)
          for (const auto *node : container->nodes())
            if (!known.contains(node->id()) &&
                !dynamic_cast<const PhGraphInterfaceNode *>(node))
              made << QString::fromStdString(node->id());
        if (!made.isEmpty() && guard)
          QMetaObject::invokeMethod(
              guard,
              [guard, made] {
                if (guard)
                  guard->setSelection(made, made.back());
              },
              Qt::QueuedConnection);
      },
      false);
}

QString PhGraphModel::viewedPart() const {
  // The innermost: what is shown is that graph's.
  for (auto it = _breadcrumbSnapshot.rbegin(); it != _breadcrumbSnapshot.rend();
       ++it)
    if (const QString path = it->toMap().value("part").toString();
        !path.isEmpty())
      return path;
  return {};
}

QString PhGraphModel::sceneAssetPath() const {
  // An open scene is named by its asset's path.
  for (const auto &info :
       PhEditor::engine().getSubsystem<PhSceneServer>().sceneInfos())
    if (info.id == _sceneId)
      return QString::fromStdString(info.name);
  return {};
}

QList<std::pair<QString, QString>> PhGraphModel::projectGraphs() const {
  QList<std::pair<QString, QString>> graphs;
  const QString own = sceneAssetPath();
  const auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  for (const auto &path : assets.assetPathsOfType(
           PhGraphLibrary::assetTypeFor(graphFamily().toStdString())))
    if (const QString file = QString::fromStdString(path);
        file != own && assets.isOffered(path))
      graphs.append({QFileInfo(file).completeBaseName(), file});
  std::ranges::sort(graphs, [](const auto &a, const auto &b) {
    return a.first.localeAwareCompare(b.first) < 0;
  });
  return graphs;
}

void PhGraphModel::addGraphs(const QStringList &paths, qreal x, qreal y) {
  std::vector<PhDragItem> items;
  for (const QString &path : paths)
    items.push_back(PhDragItem::asset(
        path, QString::fromLatin1(
                  PhGraphLibrary::assetTypeFor(graphFamily().toStdString()))));
  dropItem(PhDragItem::describe(items), x, y);
}

namespace {
// A graph that plays and one that is made into a shader have parts of their own
// kind, and no other asset has a node in the latter.
bool fitsGraph(const PhDragItem &item, const std::string &family) {
  const std::string type = item.toPayload().typeName;
  return family.empty() ? type != PhGraphLibrary::assetTypeFor(
                                      PhShaderFunctionResource::kFamily)
                        : type == PhGraphLibrary::assetTypeFor(family);
}
} // namespace

QStringList PhGraphModel::droppedScenes(const QString &descriptor) const {
  QStringList scenes;
  const auto *assets = PhEditor::engine().findSubsystem<PhAssetServer>();
  const auto *director = PhEditor::engine().findSubsystem<PhSceneDirector>();
  if (!_flowView->available() || !assets || !director)
    return scenes;
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor)) {
    if (item.kind != PhDragItem::Kind::Asset)
      continue;
    const PhAsset *asset = assets->findByPath(item.path.toStdString());
    const auto scene =
        asset ? director->findSceneAsset(asset->id) : std::nullopt;
    // A flow is a scene of a state, and not of itself; it has no pictures to
    // wire inside one.
    if (scene && (!scene->isFlow ||
                  (insideFamily().isEmpty() && scene->sceneId != _sceneId)))
      scenes << QString::fromStdString(scene->id);
  }
  return scenes;
}

void PhGraphModel::dropScenes(const QStringList &scenes, qreal x, qreal y) {
  const auto *director = PhEditor::engine().findSubsystem<PhSceneDirector>();
  const auto titleOf = [&](const QString &scene) {
    const auto asset = director->findSceneAsset(scene.toStdString());
    const std::string label = asset ? asset->label : std::string("Scene");
    return label.substr(label.find_last_of('/') + 1);
  };
  std::vector<std::shared_ptr<PhGraphNode>> made;
  if (insideFamily().isEmpty()) {
    // One state of all of them.
    auto state = std::make_shared<PhSceneStateNode>();
    std::vector<std::string> ids;
    for (const QString &scene : scenes)
      ids.push_back(scene.toStdString());
    state->setName(titleOf(scenes.front()));
    state->setScenes(ids);
    made.push_back(std::move(state));
  } else {
    for (const QString &scene : scenes) {
      auto node = std::make_shared<PhFlowSceneNode>();
      node->setName(titleOf(scene));
      node->setSceneAsset(scene.toStdString());
      made.push_back(std::move(node));
    }
  }
  addMadeNodes(std::move(made), x, y);
}

bool PhGraphModel::canDropItem(const QString &descriptor) const {
  if (!droppedScenes(descriptor).isEmpty())
    return true;
  return insideFamily().isEmpty() && viewedPart().isEmpty() &&
         PhDragItem::canDropAny(descriptor, PhDropTarget::SceneGraph) &&
         std::ranges::any_of(
             PhDragItem::parseAll(descriptor),
             [family = graphFamily().toStdString()](const PhDragItem &item) {
               return fitsGraph(item, family);
             });
}

void PhGraphModel::dropItem(const QString &descriptor, qreal x, qreal y) {
  if (!hasCurrentGraphScene() || !_cs || !viewedPart().isEmpty())
    return;
  if (const QStringList scenes = droppedScenes(descriptor); !scenes.isEmpty())
    return dropScenes(scenes, x, y);
  if (!insideFamily().isEmpty())
    return;
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  std::vector<std::shared_ptr<PhGraphNode>> made;
  const std::string family = graphFamily().toStdString();
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor)) {
    if (!fitsGraph(item, family))
      continue;
    if (auto outcome =
            drops.resolve(PhDropTarget::SceneGraph, item.toPayload());
        outcome.graphNode)
      made.push_back(std::move(outcome.graphNode));
  }
  addMadeNodes(std::move(made), x, y);
}

void PhGraphModel::addMadeNodes(std::vector<std::shared_ptr<PhGraphNode>> made,
                                qreal x, qreal y) {
  if (made.empty())
    return;
  // Several land as a staircase, none on top of another.
  float step = 0.0f;
  for (const auto &node : made) {
    node->setPosition(
        {static_cast<float>(x) + step, static_cast<float>(y) + step});
    step += 40.0f;
  }
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, made = std::move(made), groupId](PhGraph &scene) {
        PhCommandGroupScope step(cs, made.size(), "Add Nodes");
        for (const auto &node : made)
          cs->execute(
              std::make_unique<PhAddGraphNodeCommand>(&scene, node, groupId));
      });
  selectNew();
  if (synchronized)
    refresh();
}

void PhGraphModel::unpackGraph(const QString &id) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const bool synchronized =
      runSceneTask([cs = _cs, nodeId = id.toStdString()](PhGraph &scene) {
        if (auto *node = scene.findNodeRecursive(nodeId))
          cs->execute(std::make_unique<PhUnpackGraphCommand>(node));
      });
  selectNew();
  if (synchronized)
    refresh();
}

void PhGraphModel::turnIntoForEach(const QString &id) {
  if (!hasCurrentGraphScene() || !_cs)
    return;
  const bool synchronized =
      runSceneTask([cs = _cs, nodeId = id.toStdString()](PhGraph &scene) {
        if (auto *node = scene.findNodeRecursive(nodeId))
          cs->execute(std::make_unique<PhTurnIntoForEachCommand>(node));
      });
  selectNew();
  if (synchronized)
    refresh();
}

void PhGraphModel::extractGraph(const QString &id) {
  makeGraphOf(
      id, [](PhGraphRunServer &runs, PhObject *node, const std::string &path) {
        return runs.extractGraph(dynamic_cast<PhContainerNode *>(node), path);
      });
}

void PhGraphModel::duplicateGraph(const QString &id) {
  makeGraphOf(
      id, [](PhGraphRunServer &runs, PhObject *node, const std::string &path) {
        return runs.duplicateGraph(dynamic_cast<PhGraphPartNode *>(node), path);
      });
}

void PhGraphModel::makeGraphOf(
    const QString &id,
    const std::function<PhDiagnostic(PhGraphRunServer &, PhObject *,
                                     const std::string &)> &make) {
  // Beside the graph it came from, by the node's name.
  const QString own = sceneAssetPath();
  QString name;
  for (const auto &node : _nodesSnapshot)
    if (node.toMap().value("id").toString() == id)
      name = node.toMap().value("name").toString();
  if (own.isEmpty() || name.isEmpty())
    return;
  static const QRegularExpression kNotInFileNames(
      QStringLiteral("[\\\\/:*?\"<>|]"));
  name.replace(kNotInFileNames, QStringLiteral(" "));
  const QDir folder = QFileInfo(own).dir();
  auto &engine = PhEditor::engine();
  const std::string file =
      engine.getSubsystem<PhAssetServer>().uniqueNewAssetName(
          PhGraphLibrary::assetTypeFor(graphFamily().toStdString()),
          folder.path().toStdString(), name.simplified().toStdString());
  const PhDiagnostic made = make(
      engine.getSubsystem<PhGraphRunServer>(),
      PhObjectRegistry::find(id.toStdString()).get(),
      folder.filePath(QString::fromStdString(file) + QStringLiteral(".asset"))
          .toStdString());
  if (made.severity == PhSeverity::Error)
    PhEditor::instance().warn(tr("Node Graph"),
                              QString::fromStdString(made.message));
  emit assetsChanged();
  selectNew();
  refresh();
}

QVariantList PhGraphModel::nodes() const { return _nodesSnapshot; }

QVariantMap PhGraphModel::portValues() const {
  return _runView->valuesOver(_portValuesSnapshot, _nodesSnapshot,
                              _connectionsSnapshot);
}

QVariantMap PhGraphModel::nodePreviews() const { return _nodePreviewsSnapshot; }

QVariantList PhGraphModel::connections() const { return _connectionsSnapshot; }

QString PhGraphModel::graphFamily() const {
  return _breadcrumbSnapshot.isEmpty()
             ? QString()
             : _breadcrumbSnapshot.front().toMap().value("family").toString();
}

QString PhGraphModel::insideFamily() const {
  return _breadcrumbSnapshot.isEmpty() ? QString()
                                       : _breadcrumbSnapshot.back()
                                             .toMap()
                                             .value("insideFamily")
                                             .toString();
}

QStringList PhGraphModel::nodeCatalog() const {
  // The PhGraphNode base itself is excluded: a port-less node is useless.
  QStringList out;
  const std::string inside = insideFamily().toStdString();
  const std::string family = graphFamily().toStdString();
  const std::string extra = _breadcrumbSnapshot.isEmpty()
                                ? std::string()
                                : _breadcrumbSnapshot.front()
                                      .toMap()
                                      .value("extraFamily")
                                      .toString()
                                      .toStdString();
  PhTypeInfo *base = PhTypeRegistry::findType("GraphNode");
  if (!base)
    return out;
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
    // Interface anchors are managed by their group, never added directly.
    if (ti->name() == "GraphInterfaceNode")
      continue;
    if (ti->isAbstract() || ti->constructorCount() == 0)
      continue;
    // In a state there is nothing but what is made for it, and comments.
    if (!inside.empty()) {
      if (ti->inheritedMeta(PhMeta::GraphFamily) == inside ||
          ti == PhTypeRegistry::getType<PhCommentNode>())
        out << QString::fromStdString(ti->name());
      continue;
    }
    if (PhGraph::takesNode(family, *ti) ||
        (!extra.empty() && PhGraph::takesNode(extra, *ti)))
      out << QString::fromStdString(ti->name());
  }
  out.removeDuplicates();
  return out;
}

qreal PhGraphModel::textHeight(const QString &text, qreal width,
                               int pixelSize) const {
  QFont font = QGuiApplication::font();
  font.setPixelSize(std::max(1, pixelSize));
  return QFontMetricsF(font)
      .boundingRect(QRectF(0.0, 0.0, std::max(width, 1.0), 1.0e6),
                    Qt::TextWordWrap | Qt::TextWrapAnywhere, text)
      .height();
}

QString PhGraphModel::addNode(const QString &typeName, qreal x, qreal y) {
  if (!hasCurrentGraphScene())
    return {};

  std::shared_ptr<PhGraphNode> node;
  if (PhTypeInfo *ti = PhTypeRegistry::findType(typeName.toStdString())) {
    PhVariant v = ti->create(std::vector<PhVariant>{});
    if (auto sp = v.objectRef())
      node = std::static_pointer_cast<PhGraphNode>(sp);
  }
  if (!node)
    node = std::make_shared<PhGraphNode>(typeName.toStdString());

  // Base nodes ship without ports; give them a connectable default pair. Groups
  // are the exception: their ports are the interface slots the user adds.
  // And a comment has nothing to be wired, nor has a scene none is chosen of.
  if (node->allPorts().empty() &&
      !dynamic_cast<PhSceneFlowPart *>(node.get()) &&
      !dynamic_cast<PhContainerNode *>(node.get()) &&
      !dynamic_cast<PhCommentNode *>(node.get())) {
    node->addInput("in");
    node->addOutput("out");
  }
  node->setPosition({static_cast<float>(x), static_cast<float>(y)});

  const QString nodeId = QString::fromStdString(node->id());
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized = runSceneTask(
      [cs = _cs, node = std::move(node), groupId](PhGraph &scene) mutable {
        if (!node)
          return;
        if (cs)
          cs->execute(std::make_unique<PhAddGraphNodeCommand>(
              &scene, std::move(node), groupId));
        else
          scene.addNodeToGroup(groupId, std::move(node));
      });

  if (synchronized)
    refresh();
  return nodeId;
}

namespace {

std::vector<std::string> toIds(const QStringList &ids) {
  std::vector<std::string> out;
  for (const QString &id : ids)
    out.push_back(id.toStdString());
  return out;
}

} // namespace

void PhGraphModel::removeNodes(const QStringList &ids) {
  if (hasCurrentGraphScene() &&
      PhSelectionEdits(_selection).remove(_sceneId, toIds(ids)))
    refresh();
}

void PhGraphModel::duplicateNodes(const QStringList &ids) {
  if (hasCurrentGraphScene() &&
      !PhSelectionEdits(_selection).duplicate(_sceneId, toIds(ids)).empty())
    refresh();
}

void PhGraphModel::copyNodes(const QStringList &ids) {
  if (hasCurrentGraphScene())
    PhSelectionEdits(_selection).copy(_sceneId, toIds(ids));
}

void PhGraphModel::cutNodes(const QStringList &ids) {
  if (hasCurrentGraphScene() &&
      PhSelectionEdits(_selection).cut(_sceneId, toIds(ids)))
    refresh();
}

void PhGraphModel::pasteNodes() {
  if (hasCurrentGraphScene() &&
      !PhSelectionEdits(_selection)
           .paste(_sceneId, currentGroupId().toStdString())
           .empty())
    refresh();
}

void PhGraphModel::setNodePosition(const QString &id, qreal x, qreal y) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const auto position = std::make_shared<PhVector2f>(static_cast<float>(x),
                                                     static_cast<float>(y));
  applyGraphPropertyEdit(
      [nodeId, position](PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        auto *node = scene.findNodeRecursive(nodeId);
        if (!node)
          return std::nullopt;
        return PhScenePropertyEdit{PhRef<PhObject>(node), "position",
                                   PhVariant(position)};
      });
}

void PhGraphModel::newNodeAsset(const QString &id, const QString &name,
                                const QString &typeName) {
  if (const QString made = PhEditor::instance().newAsset(typeName);
      !made.isEmpty() && hasCurrentGraphScene())
    applyGraphPropertyEdit(
        [nodeId = id.toStdString(), propertyName = name.toStdString(),
         made = made.toStdString(), resource = phResolveResourceById(made)](
            PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
          return phMakeNewAssetEdit(scene.findNodeRecursive(nodeId),
                                    propertyName, made, resource);
        });
}

void PhGraphModel::setNodeProperty(const QString &id, const QString &name,
                                   const QVariant &value) {
  if (!hasCurrentGraphScene())
    return;
  applyGraphPropertyEdit(
      [nodeId = id.toStdString(), propertyName = name.toStdString(),
       value = phPlainQmlValue(value)](
          PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        return phMakeValueEdit(scene.findNodeRecursive(nodeId), propertyName,
                               value);
      });
}

void PhGraphModel::setNodeRefProperty(const QString &id, const QString &name,
                                      const QString &refId) {
  if (!hasCurrentGraphScene())
    return;
  // Resolved here because it may open an asset; an object id resolves to
  // nothing, and the edit then stores the id itself.
  auto resource = phResolveResourceById(refId);
  applyGraphPropertyEdit(
      [nodeId = id.toStdString(), propertyName = name.toStdString(),
       refId = refId.toStdString(),
       resource](PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        return phMakeRefEdit(scene.findNodeRecursive(nodeId), propertyName,
                             refId, resource);
      });
}

void PhGraphModel::setNodeRefPropertyFromAsset(const QString &id,
                                               const QString &name,
                                               const QString &assetPath) {
  if (!hasCurrentGraphScene())
    return;
  auto resource = phResolveAssetResource(assetPath);
  if (!resource)
    return;
  applyGraphPropertyEdit(
      [nodeId = id.toStdString(), propertyName = name.toStdString(),
       resource](PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        return phMakeRefEdit(scene.findNodeRecursive(nodeId), propertyName,
                             resource->id(), resource);
      });
}

QVariantList PhGraphModel::refCandidates(const QString &typeName) const {
  return phRefCandidates(typeName);
}

void PhGraphModel::beginEdit() {
  if (!hasCurrentGraphScene())
    return;
  if (auto runtime = runtimeForScene()) {
    _propertyEditSceneId = _sceneId;
    _propertyEditSessionId = reinterpret_cast<uintptr_t>(this);
    _propertyEditActive = true;
    const bool threaded = runtime->isThreaded();
    runtime->beginPropertyEdit(_propertyEditSessionId);
    if (!threaded)
      runtime->flush();
  }
}

void PhGraphModel::endEdit() { finishPropertyEdit(true); }

void PhGraphModel::beginCommandGroup(const std::string &label) {
  if (!_cs)
    return;
  // Posted as a runtime task so it is ordered before the property-edit flushes
  // (which run in tasks on the runtime thread). While the group is open, each
  // per-node PhSetPropertyCommand is folded into it instead of the history.
  if (auto runtime = runtimeForScene()) {
    PhCommandServer *cs = _cs;
    runtime->postTask([cs, label](PhScene &) { cs->beginGroup(label); });
    if (!runtime->isThreaded())
      runtime->flush();
  }
}

void PhGraphModel::endCommandGroup() {
  if (!_cs)
    return;
  if (auto runtime = runtimeForScene()) {
    PhCommandServer *cs = _cs;
    runtime->postTask([cs](PhScene &) { cs->endGroup(); });
    if (!runtime->isThreaded())
      runtime->flush();
  }
}

void PhGraphModel::beginNodeDrag() { beginCommandGroup("Move Nodes"); }

void PhGraphModel::endNodeDrag() { endCommandGroup(); }

void PhGraphModel::setNodesProperty(const QStringList &ids, const QString &name,
                                    const QVariant &value) {
  if (!hasCurrentGraphScene() || ids.isEmpty())
    return;
  if (ids.size() == 1) {
    setNodeProperty(ids.front(), name, value);
    return;
  }
  // The way a drag moves many nodes: one edit gesture inside one group.
  beginEdit();
  beginCommandGroup("Change Nodes");
  for (const QString &id : ids)
    setNodeProperty(id, name, value);
  endEdit();
  endCommandGroup();
}

void PhGraphModel::process() {
  if (!hasCurrentGraphScene())
    return;
  const bool synchronized =
      runSceneTask([](PhGraph &scene) { scene.process(); });
  if (synchronized)
    refresh();
}

void PhGraphModel::executeNode(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const bool synchronized = runSceneTask([nodeId](PhGraph &scene) {
    scene.processNode(scene.findNodeRecursive(nodeId));
  });
  if (synchronized)
    refresh();
}

void PhGraphModel::runFromNode(const QString &id, const QString &runId) {
  if (!hasCurrentGraphScene())
    return;
  runSceneTask(
      [nodeId = id.toStdString(), runId = runId.toStdString()](PhGraph &scene) {
        if (auto *runs = PhEditor::engine().findSubsystem<PhGraphRunServer>())
          runs->rerunGraph(scene, runId, nodeId);
      });
  _runView->followLatest();
}

QString PhGraphModel::askChat(const QString &nodeId, const QString &message,
                              const QString &session) {
  QString id;
  if (auto runtime = runtimeForScene())
    runtime->runTaskSync([&](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneGraph)
        return;
      if (auto *chat = dynamic_cast<PhChatTriggerNode *>(
              static_cast<PhGraphScene &>(scene).graph().findNodeRecursive(
                  nodeId.toStdString())))
        id = QString::fromStdString(
            chat->ask(message.toStdString(), session.toStdString()));
    });
  return id;
}

QVariantMap PhGraphModel::chatAnswer(const QString &nodeId, const QString &id) {
  QVariantMap answer{{"state", QStringLiteral("failed")},
                     {"error", tr("The Chat Trigger is gone.")}};
  if (auto runtime = runtimeForScene())
    runtime->runTaskSync([&](PhScene &scene) {
      if (scene.sceneType() != PhScene::SceneType::SceneGraph)
        return;
      auto *chat = dynamic_cast<PhChatTriggerNode *>(
          static_cast<PhGraphScene &>(scene).graph().findNodeRecursive(
              nodeId.toStdString()));
      if (!chat)
        return;
      answer.clear();
      if (const auto values = chat->answerOf(id.toStdString())
                                  .getAs<std::map<std::string, PhVariant>>())
        for (const auto &[key, value] : *values)
          answer[QString::fromStdString(key)] =
              QString::fromStdString(value.toString());
    });
  return answer;
}

void PhGraphModel::endSession(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  runSceneTask([nodeId = id.toStdString()](PhGraph &scene) {
    if (auto *going =
            dynamic_cast<PhContainerNode *>(scene.findNodeRecursive(nodeId)))
      going->cancel();
  });
}

bool PhGraphModel::connectPorts(const QString &fromPortId,
                                const QString &toPortId) {
  if (!hasCurrentGraphScene())
    return false;
  const std::string fromId = fromPortId.toStdString();
  const std::string toId = toPortId.toStdString();
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, fromId, toId, groupId](PhGraph &scene) {
        auto *from = scene.findPort(fromId);
        auto *to = scene.findPort(toId);
        if (!from || !to)
          return;
        // Cannot rewire a locked node.
        for (auto *p : {from, to})
          if (auto *n = p->node(); n && n->isLockedInHierarchy())
            return;
        if (from->isInput() && to->isOutput())
          std::swap(from, to);
        if (!scene.canConnect(from, to))
          return;
        if (cs)
          cs->execute(std::make_unique<PhConnectGraphCommand>(&scene, from, to,
                                                              groupId));
        else if (auto *container = scene.containerForGroup(groupId))
          container->connect(from, to);
      });
  if (synchronized)
    refresh();
  return true;
}

void PhGraphModel::setConnectionPoints(const QString &id,
                                       const QVariantList &points) {
  if (!hasCurrentGraphScene())
    return;
  const auto way = std::make_shared<std::vector<PhVector2f>>();
  for (const QVariant &each : points) {
    const QVariantMap point = each.toMap();
    way->emplace_back(point.value("x").toFloat(), point.value("y").toFloat());
  }
  applyGraphPropertyEdit(
      [connectionId = id.toStdString(),
       groupId = currentGroupId().toStdString(),
       way](PhGraph &scene) -> std::optional<PhScenePropertyEdit> {
        auto *container = scene.containerForGroup(groupId);
        if (!container)
          return std::nullopt;
        for (auto *connection : container->connections()) {
          if (connection->id() != connectionId)
            continue;
          // As it cannot be removed from a locked node.
          for (auto *p : {connection->fromPort(), connection->toPort()})
            if (auto *n = p ? p->node() : nullptr;
                n && n->isLockedInHierarchy())
              return std::nullopt;
          return PhScenePropertyEdit{PhRef<PhObject>(connection), "points",
                                     PhVariant(way)};
        }
        return std::nullopt;
      });
}

void PhGraphModel::removeConnection(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string connectionId = id.toStdString();
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized = runSceneTask([cs = _cs, connectionId,
                                          groupId](PhGraph &scene) {
    auto *container = scene.containerForGroup(groupId);
    if (!container)
      return;
    for (auto *connection : container->connections()) {
      if (connection->id() != connectionId)
        continue;
      // Cannot remove a connection touching a locked node.
      for (auto *p : {connection->fromPort(), connection->toPort()})
        if (auto *n = p ? p->node() : nullptr; n && n->isLockedInHierarchy())
          return;
      if (cs)
        cs->execute(std::make_unique<PhDisconnectGraphCommand>(
            &scene, connection, groupId));
      else
        container->removeConnection(connection);
      return;
    }
  });
  if (synchronized)
    refresh();
}

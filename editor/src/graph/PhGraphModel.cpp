#include "PhGraphModel.hpp"
#include "PhEditor.hpp"
#include "PhLiveImageProvider.hpp"
#include "PhScriptCreate.hpp"

#include <PhAddGraphNodeCommand.hpp>
#include <PhAddGroupSlotCommand.hpp>
#include <PhAssetServer.hpp>
#include <PhAsyncGraphNode.hpp>
#include <PhBaseClassInfo.hpp>
#include <PhCommandServer.hpp>
#include <PhConnectGraphCommand.hpp>
#include <PhDateTime.hpp>
#include <PhDisconnectGraphCommand.hpp>
#include <PhEditGroupSlotCommand.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhFilePath.hpp>
#include <PhGraphArchive.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphContainer.hpp>
#include <PhGraphInterfaceNode.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhGroupNode.hpp>
#include <PhGroupNodesCommand.hpp>
#include <PhImage.hpp>
#include <PhImagePreviewNode.hpp>
#include <PhObject.hpp>
#include <PhObjectRegistry.hpp>
#include <PhPropertyInfo.hpp>
#include <PhRef.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <PhRemoveGroupSlotCommand.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScriptHost.hpp>
#include <PhScriptNaming.hpp>
#include <PhScriptResource.hpp>
#include <PhScriptType.hpp>
#include <PhScriptingServer.hpp>
#include <PhTensor.hpp>
#include <PhTypeChain.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhUngroupNodesCommand.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>

#include <QCursor>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <unordered_set>

namespace {
struct GraphTargetOptions {
  QVariantList objectOptions;
  QVariantMap propertyOptionsByObjectId;
};

GraphTargetOptions buildTargetOptions();
QVariantList buildNodeSnapshot(PhGraphContainer &container,
                               const GraphTargetOptions &targetOptions);
QVariantMap buildPortValuesSnapshot(PhGraphContainer &container);
QVariantList buildConnectionSnapshot(PhGraphContainer &container);
QString nodeTypeLabel(const QString &typeName);

using PhPreviewFrames =
    std::vector<std::pair<std::string, std::shared_ptr<const PhImage>>>;
PhPreviewFrames buildPreviewFrames(PhGraphContainer &container);

// Container the canvas currently shows, resolved from the model's group path.
// Returns null if the path is stale (a group along it was deleted).
PhGraphContainer *containerForPath(PhGraphScene &scene,
                                   const std::vector<std::string> &path) {
  PhGraphContainer *container = &scene.rootContainer();
  for (const auto &groupId : path) {
    auto *group = dynamic_cast<PhGroupNode *>(container->findNode(groupId));
    if (!group)
      return nullptr;
    container = &group->container();
  }
  return container;
}

QVariantList buildBreadcrumb(PhGraphScene &scene,
                             const std::vector<std::string> &path) {
  QVariantList out;
  QVariantMap root;
  root["id"] = QString();
  root["name"] = QStringLiteral("Root");
  out.append(root);
  for (const auto &groupId : path) {
    auto *node = scene.findNodeRecursive(groupId);
    QVariantMap m;
    m["id"] = QString::fromStdString(groupId);
    m["name"] = node ? QString::fromStdString(node->getName())
                     : QStringLiteral("(missing)");
    out.append(m);
  }
  return out;
}

QString previewKeyFor(const std::string &sceneId, const std::string &nodeId) {
  return QStringLiteral("graph/%1/%2")
      .arg(QString::fromStdString(sceneId), QString::fromStdString(nodeId));
}
} // namespace

PhGraphModel::PhGraphModel(QObject *parent) : QObject(parent) {
  // Always-on value repaint: while the scene runs (started from the
  // Inspector), emit the lightweight portValuesChanged so QML refreshes live
  // port values without rebuilding the canvas — a full graphChanged rebuild
  // every repaint would destroy in-progress edits and drags. Evaluation itself
  // is driven by runtime update on the scene loop.
  _refreshTimer = new QTimer(this);
  _refreshTimer->setInterval(33);
  connect(_refreshTimer, &QTimer::timeout, this, [this]() {
    if (!_sceneId.empty())
      rebuildPortValues();
  });
  _refreshTimer->start();
}

PhGraphModel::~PhGraphModel() {
  finishPropertyEdit(false);
  clearNodePreviews();
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);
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
  _targetCandidatesSnapshot.clear();
  _targetPropertyOptionsSnapshot.clear();
  refresh();
}

void PhGraphModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (_cs) {
    QPointer<PhGraphModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      if (guard)
        QMetaObject::invokeMethod(guard, &PhGraphModel::refresh,
                                  Qt::QueuedConnection);
    });
  }
}

void PhGraphModel::refresh() { rebuildSnapshots(true); }

bool PhGraphModel::hasCurrentGraphScene() const {
  if (_sceneId.empty())
    return false;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!ss)
    return false;
  auto type = ss->getSceneTypeForId(_sceneId);
  return type && *type == PhScene::SceneType::SceneGraph;
}

std::shared_ptr<PhSceneRuntime> PhGraphModel::runtimeForScene() const {
  return runtimeForSceneId(_sceneId);
}

float PhGraphModel::sceneFps() const {
  auto runtime = runtimeForScene();
  return runtime ? runtime->getCurrentFPS() : 0.0f;
}

std::shared_ptr<PhSceneRuntime>
PhGraphModel::runtimeForSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return nullptr;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(sceneId) : nullptr;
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

bool PhGraphModel::runSceneTask(std::function<void(PhGraphScene &)> task,
                                bool refreshWhenThreaded) {
  if (!hasCurrentGraphScene() || !task)
    return false;

  auto wrapped = [task = std::move(task)](PhScene &scene) {
    if (scene.getSceneType() == PhScene::SceneType::SceneGraph)
      task(static_cast<PhGraphScene &>(scene));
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
    std::function<std::optional<PhScenePropertyEdit>(PhGraphScene &)> make) {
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
          if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
            return std::nullopt;
          return make(static_cast<PhGraphScene &>(scene));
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

void PhGraphModel::rebuildTargetSnapshots() {
  const GraphTargetOptions options = buildTargetOptions();
  _targetCandidatesSnapshot = options.objectOptions;
  _targetPropertyOptionsSnapshot = options.propertyOptionsByObjectId;
}

void PhGraphModel::rebuildSnapshots(bool emitChanged) {
  if (!hasCurrentGraphScene()) {
    _nodesSnapshot.clear();
    _connectionsSnapshot.clear();
    _portValuesSnapshot.clear();
    _targetCandidatesSnapshot.clear();
    _targetPropertyOptionsSnapshot.clear();
    if (emitChanged)
      emit graphChanged();
    return;
  }

  rebuildTargetSnapshots();
  GraphTargetOptions targetOptions{_targetCandidatesSnapshot,
                                   _targetPropertyOptionsSnapshot};
  const std::vector<std::string> path = _containerPath;

  auto apply = [this, emitChanged](QVariantList nodes, QVariantList connections,
                                   QVariantMap portValues,
                                   QVariantList breadcrumb) {
    _nodesSnapshot = std::move(nodes);
    _connectionsSnapshot = std::move(connections);
    _portValuesSnapshot = std::move(portValues);
    _breadcrumbSnapshot = std::move(breadcrumb);
    if (emitChanged)
      emit graphChanged();
    emit portValuesChanged();
    emit breadcrumbChanged();
  };

  // Resolve the visible container from the group path; fall back to root if the
  // path went stale (a group was deleted out from under us).
  auto build = [path](PhGraphScene &graph, QVariantList &nodes,
                      QVariantList &connections, QVariantMap &portValues,
                      QVariantList &breadcrumb,
                      const GraphTargetOptions &options) {
    PhGraphContainer *container = containerForPath(graph, path);
    std::vector<std::string> effectivePath = path;
    if (!container) {
      container = &graph.rootContainer();
      effectivePath.clear();
    }
    nodes = buildNodeSnapshot(*container, options);
    connections = buildConnectionSnapshot(*container);
    portValues = buildPortValuesSnapshot(*container);
    breadcrumb = buildBreadcrumb(graph, effectivePath);
  };

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantList nodes;
      QVariantList connections;
      QVariantMap portValues;
      QVariantList breadcrumb;
      runtime->runTaskSync([&](PhScene &scene) mutable {
        if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
          return;
        build(static_cast<PhGraphScene &>(scene), nodes, connections,
              portValues, breadcrumb, targetOptions);
      });
      apply(std::move(nodes), std::move(connections), std::move(portValues),
            std::move(breadcrumb));
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask(
        [guard, sceneId, emitChanged, build,
         targetOptions = std::move(targetOptions)](PhScene &scene) mutable {
          if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
            return;
          QVariantList nodes;
          QVariantList connections;
          QVariantMap portValues;
          QVariantList breadcrumb;
          build(static_cast<PhGraphScene &>(scene), nodes, connections,
                portValues, breadcrumb, targetOptions);
          if (!guard)
            return;
          QMetaObject::invokeMethod(
              guard,
              [guard, sceneId, emitChanged, nodes = std::move(nodes),
               connections = std::move(connections),
               portValues = std::move(portValues),
               breadcrumb = std::move(breadcrumb)]() mutable {
                if (!guard || guard->_sceneId != sceneId)
                  return;
                guard->_nodesSnapshot = std::move(nodes);
                guard->_connectionsSnapshot = std::move(connections);
                guard->_portValuesSnapshot = std::move(portValues);
                guard->_breadcrumbSnapshot = std::move(breadcrumb);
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
  _targetCandidatesSnapshot.clear();
  _targetPropertyOptionsSnapshot.clear();
  if (emitChanged)
    emit graphChanged();
}

void PhGraphModel::rebuildPortValues() {
  if (!hasCurrentGraphScene()) {
    _portValuesSnapshot.clear();
    emit portValuesChanged();
    clearNodePreviews();
    return;
  }

  const std::vector<std::string> path = _containerPath;
  auto resolve = [path](PhGraphScene &graph) {
    PhGraphContainer *container = containerForPath(graph, path);
    return container ? container : &graph.rootContainer();
  };

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantMap values;
      PhPreviewFrames frames;
      runtime->runTaskSync([&values, &frames, resolve](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
          return;
        auto *container = resolve(static_cast<PhGraphScene &>(scene));
        values = buildPortValuesSnapshot(*container);
        frames = buildPreviewFrames(*container);
      });
      _portValuesSnapshot = std::move(values);
      emit portValuesChanged();
      applyNodePreviews(frames);
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask([guard, sceneId, resolve](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
        return;
      auto *container = resolve(static_cast<PhGraphScene &>(scene));
      QVariantMap values = buildPortValuesSnapshot(*container);
      PhPreviewFrames frames = buildPreviewFrames(*container);
      if (!guard)
        return;
      QMetaObject::invokeMethod(
          guard,
          [guard, sceneId, values = std::move(values),
           frames = std::move(frames)]() mutable {
            if (!guard || guard->_sceneId != sceneId)
              return;
            guard->_portValuesSnapshot = std::move(values);
            emit guard->portValuesChanged();
            guard->applyNodePreviews(frames);
          },
          Qt::QueuedConnection);
    });
    return;
  }

  _portValuesSnapshot.clear();
  emit portValuesChanged();
  clearNodePreviews();
}

void PhGraphModel::applyNodePreviews(const PhPreviewFrames &frames) {
  QVariantMap previews;
  QHash<QString, const void *> published;
  for (const auto &[nodeId, image] : frames) {
    const QString key = previewKeyFor(_sceneId, nodeId);
    const auto it = _publishedPreviews.constFind(key);
    if (it == _publishedPreviews.constEnd() || it.value() != image.get())
      PhLiveImageProvider::publish(key, image);
    published[key] = image.get();
    previews[QString::fromStdString(nodeId)] = PhLiveImageProvider::urlFor(key);
  }
  for (auto it = _publishedPreviews.constBegin();
       it != _publishedPreviews.constEnd(); ++it)
    if (!published.contains(it.key()))
      PhLiveImageProvider::unpublish(it.key());
  _publishedPreviews = std::move(published);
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
  if (!_nodePreviewsSnapshot.isEmpty()) {
    _nodePreviewsSnapshot.clear();
    emit nodePreviewsChanged();
  }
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
                focusNode(QString::fromStdString(sel.objectId));
            });
  }
}

void PhGraphModel::selectNode(const QString &id) {
  if (!_selection)
    return;
  if (_sceneId.empty()) {
    _selection->clear();
    return;
  }
  if (id.isEmpty()) {
    // Empty canvas: pick the scene itself, mirroring the 2D viewport.
    _selection->selectSceneId(_sceneId);
    return;
  }

  const std::string nodeId = id.toStdString();
  const std::string sceneId = _sceneId;
  QPointer<PhGraphModel> guard(this);
  QPointer<PhSelectionModel> selection(_selection);
  runSceneTask(
      [guard, selection, sceneId, nodeId](PhGraphScene &graph) {
        const bool found = graph.findNodeRecursive(nodeId) != nullptr;
        if (!guard || !selection)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, selection, sceneId, nodeId, found] {
              if (!guard || !selection)
                return;
              if (found) {
                if (selection->selectObjectId(PhSelectionModel::Kind::GraphNode,
                                              nodeId, sceneId)) {
                  return;
                }
              }
              selection->selectSceneId(sceneId);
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
      [guard, nodeId](PhGraphScene &scene) {
        auto *node = scene.findNodeRecursive(nodeId);
        if (!node)
          return;
        // Group path from the root down to the node's parent group.
        std::vector<std::string> path;
        for (auto *group = node->getParent(); group; group = group->getParent())
          path.push_back(group->getId());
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
  // Highlight only when the selected graph node lives in this canvas's scene.
  if (selection.kind == PhSelectionModel::Kind::GraphNode &&
      selection.sceneId == _sceneId && !selection.objectId.empty())
    emit selectionChanged(QString::fromStdString(selection.objectId));
  else
    emit selectionChanged({});
}

void PhGraphModel::showNodeMenu(const QString &id) {
  auto *parent = qobject_cast<QWidget *>(this->parent());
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

  // Interface anchors (Group Input / Group Output): their menu manages the
  // open group's interface pins. Input anchor exposes group inputs as its
  // output pins; output anchor exposes group outputs as its input pins.
  if (nodeMap.value("isAnchor").toBool()) {
    const bool output = nodeMap.value("anchorSide").toString() == "output";
    const QVariantList pins =
        (output ? nodeMap.value("inputs") : nodeMap.value("outputs")).toList();
    QMenu menu(parent);
    const int next = pins.size() + 1;
    const QString base = output ? QStringLiteral("out") : QStringLiteral("in");
    menu.addAction(output ? tr("Add Output") : tr("Add Input"), this,
                   [this, output, base, next] {
                     addGroupSlot(output, false, base + QString::number(next));
                   });
    menu.addAction(output ? tr("Add Exec Output") : tr("Add Exec Input"), this,
                   [this, output, next] {
                     addGroupSlot(output, true,
                                  QStringLiteral("exec") +
                                      QString::number(next));
                   });
    if (!pins.isEmpty()) {
      menu.addSeparator();
      const QStringList dataTypes = {"any",  "number", "string", "bool",
                                     "vec2", "vec3",   "image",  "tensor"};
      for (const auto &pin : pins) {
        const auto pm = pin.toMap();
        const QString portId = pm.value("id").toString();
        const QString name = pm.value("name").toString();
        const QString dtype = pm.value("dataType").toString();
        const bool isExec = pm.value("kind").toString() == "exec";
        QMenu *pinMenu = menu.addMenu(name);
        pinMenu->addAction(
            tr("Rename…"), this, [this, parent, portId, name, dtype, isExec] {
              bool ok = false;
              const QString nn =
                  QInputDialog::getText(parent, tr("Rename Pin"), tr("Name:"),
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
            tr("Custom…"), this, [this, parent, portId, name, dtype] {
              bool ok = false;
              const QString ct =
                  QInputDialog::getText(parent, tr("Pin Type"), tr("Type:"),
                                        QLineEdit::Normal, dtype, &ok);
              if (ok && !ct.isEmpty())
                editGroupSlot(portId, name, ct, false);
            });
        pinMenu->addSeparator();
        pinMenu->addAction(tr("Remove"), this,
                           [this, portId] { removeGroupSlotForPort(portId); });
      }
    }
    menu.exec(QCursor::pos());
    return;
  }

  QMenu menu(parent);

  // Group the current multi-selection (falling back to just this node). Hidden
  // for anchors, which cannot be grouped.
  QStringList groupSel =
      _canvasSelection.contains(id) ? _canvasSelection : QStringList{id};
  menu.addAction(tr("Group Selection (%1)").arg(groupSel.size()), this,
                 [this, groupSel] { groupNodes(groupSel); });

  if (isGroup) {
    menu.addAction(tr("Enter Group"), this, [this, id] { enterGroup(id); });
    menu.addAction(tr("Ungroup"), this, [this, id] { ungroupNode(id); });
    menu.addAction(tr("Save as Prefab…"), this, [this, id, parent] {
      const QString path = QFileDialog::getSaveFileName(
          parent, tr("Save Group Prefab"), QString(),
          tr("Graph Prefab (*.prefab *.graph)"));
      if (!path.isEmpty())
        saveGroupPrefab(id, path);
    });
    menu.addSeparator();
  }
  // The script on this node, if it has one -- or the offer to write one. A
  // node kind that is not scriptable gets neither.
  const QString scriptClass = nodeMap.value("scriptClass").toString();
  const bool embedded = nodeMap.value("scriptEmbedded").toBool();
  if (!scriptClass.isEmpty() || nodeMap.value("scriptable").toBool()) {
    if (scriptClass.isEmpty()) {
      const auto languages = phScriptLanguageChoices();
      QMenu *sub = languages.size() == 1 ? nullptr
                                         : menu.addMenu(tr("New Embedded "
                                                           "Script"));
      for (const auto &[label, extension] : languages) {
        const QString title =
            sub ? label + QStringLiteral("...") : tr("New Embedded Script...");
        QObject::connect((sub ? sub : &menu)->addAction(title),
                         &QAction::triggered, this,
                         [this, id, label] { addEmbeddedScript(id, label); });
      }
    } else {
      if (embedded)
        menu.addAction(tr("Edit Script"), this,
                       [this, id] { editNodeScript(id); });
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

  menu.addAction(tr("Execute Node"), this, [this, id] { executeNode(id); });
  menu.addAction(locked ? tr("Unlock") : tr("Lock"), this, [this, id, locked] {
    const std::string nodeId = id.toStdString();
    applyGraphPropertyEdit(
        [nodeId,
         locked](PhGraphScene &scene) -> std::optional<PhScenePropertyEdit> {
          auto *node = scene.findNodeRecursive(nodeId);
          if (!node)
            return std::nullopt;
          return PhScenePropertyEdit{PhRef<PhObject>(node), "locked",
                                     PhVariant(!locked)};
        });
  });
  QAction *del = menu.addAction(tr("Delete Node"), this, [this, id] {
    removeNode(id);
    selectNode("");
  });
  del->setEnabled(!locked);
  menu.exec(QCursor::pos());
}

bool PhGraphModel::addEmbeddedScript(const QString &nodeId,
                                     const QString &language) {
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting || nodeId.isEmpty())
    return false;

  // The base is the node's own kind: a script extends what the object already
  // is, and the menu only offered this for a kind scripts may extend.
  QString baseType;
  for (const auto &entry : _nodesSnapshot) {
    const auto map = entry.toMap();
    if (map.value("id").toString() == nodeId) {
      baseType = map.value("type").toString();
      break;
    }
  }
  if (baseType.isEmpty())
    return false;

  const QString name = PhEditor::getInstance().promptText(
      tr("New Embedded Script"), tr("Class name:"),
      QStringLiteral("NewScript"));
  if (name.trimmed().isEmpty())
    return false;

  const std::string className =
      PhScriptNaming::classIdentifier(name.trimmed().toStdString());
  if (const std::string conflict = PhScriptType::nameConflict(className);
      !conflict.empty()) {
    PhEditor::getInstance().warn(
        tr("New Embedded Script"),
        tr("%1.\n\nPick another name.").arg(QString::fromStdString(conflict)));
    return false;
  }

  const std::string code = scripting->getSourceTemplate(
      language.toStdString(), name.trimmed().toStdString(),
      baseType.toStdString());
  if (code.empty())
    return false;

  const std::string id = nodeId.toStdString();
  const std::string languageName = language.toStdString();
  runSceneTask([id, code, languageName, className](PhGraphScene &) {
    PhObject *object = PhObjectRegistry::resolve(id);
    if (!object)
      return;
    PhScriptHost &host = object->ensureScriptHost();
    host.setScriptMode(PhScriptSourceMode::Embedded);
    host.setScriptLanguage(languageName);
    host.setScriptClass(className);
    host.setScriptCode(code);
    object->reloadScript();
  });
  return true;
}

void PhGraphModel::editNodeScript(const QString &nodeId) {
  if (!nodeId.isEmpty())
    emit scriptEditRequested(QString::fromStdString(_sceneId), nodeId);
}

void PhGraphModel::reassignNodeScript(const QString &nodeId) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!assets || !scripting || nodeId.isEmpty())
    return;

  const QString assetsRoot =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
  const QString chosen = PhEditor::getInstance().pickPath(
      QStringLiteral("open"), tr("Reassign Script"), tr("Scripts (*.py *.cs)"),
      assetsRoot);
  if (chosen.isEmpty())
    return;

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(chosen.toStdString()));
  const std::vector<PhScriptClass> classes =
      script ? scripting->classesOfScript(script)
             : std::vector<PhScriptClass>{};
  if (classes.empty()) {
    PhEditor::getInstance().warn(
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

  const std::string id = nodeId.toStdString();
  runSceneTask([id, script, className](PhGraphScene &) {
    PhObject *object = PhObjectRegistry::resolve(id);
    if (!object)
      return;
    // The values authored against the old class stay: they are the object's
    // data, not the class's, so a class with the same members finds them.
    PhScriptHost &host = object->ensureScriptHost();
    host.setScriptMode(PhScriptSourceMode::Asset);
    host.setScriptAsset(PhSharedRef<PhScriptResource>(script));
    host.setScriptClass(className);
    object->reloadScript();
  });
}

void PhGraphModel::removeNodeScript(const QString &nodeId) {
  const std::string id = nodeId.toStdString();
  if (id.empty())
    return;
  runSceneTask([id](PhGraphScene &) {
    PhObject *object = PhObjectRegistry::resolve(id);
    if (!object)
      return;
    // The source, not just the instance: the node goes back to being an
    // ordinary one of its own kind, and its pins go with the class.
    object->ensureScriptHost().setScriptSource({});
    object->ensureScriptHost().detachScript();
  });
}

void PhGraphModel::showAddMenu(qreal worldX, qreal worldY) {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);

  // Group the current selection, if any, from the canvas background too.
  if (!_canvasSelection.isEmpty()) {
    const QStringList sel = _canvasSelection;
    menu.addAction(tr("Group Selection (%1)").arg(sel.size()), this,
                   [this, sel] { groupNodes(sel); });
    menu.addSeparator();
  }

  // Group node types into submenus by their reflected "category" metadata
  // (nodes/plugins self-declare via type_meta("category", ...), inheriting a
  // base's grouping when they declare none). Uncategorized types fall into
  // "Other".
  std::map<QString, QStringList> byCategory;
  for (const QString &type : nodeCatalog()) {
    byCategory[QString::fromStdString(PhTypeChain::metadataString(
                   type.toStdString(), PhMeta::Category, "Other"))]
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
  byCategory[kScriptCategory];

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
          phScriptBaseChoices(QStringLiteral("GraphNode")),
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
  };

  for (auto &[category, types] : byCategory)
    if (category != QStringLiteral("Other"))
      appendCategory(category, types);
  if (auto it = byCategory.find(QStringLiteral("Other"));
      it != byCategory.end())
    appendCategory(it->first, it->second);

  menu.addSeparator();
  menu.addAction(tr("Add Prefab Instance…"), this,
                 [this, parent, worldX, worldY] {
                   const QString path = QFileDialog::getOpenFileName(
                       parent, tr("Add Graph Prefab"), QString(),
                       tr("Graph Prefab (*.prefab *.graph)"));
                   if (!path.isEmpty())
                     addPrefabInstance(path, worldX, worldY);
                 });

  menu.exec(QCursor::pos());
}

namespace {
// Human-readable port value. Vector object-refs would otherwise stringify as
// "[object @ 0x..]"; format them as (x, y[, z]).
QString formatPortValue(const PhVariant &v) {
  if (!v.isValid())
    return {};
  if (auto vec3 = v.getAs<PhVector3f>())
    return QStringLiteral("(%1, %2, %3)")
        .arg(QString::number(vec3->x(), 'g', 4),
             QString::number(vec3->y(), 'g', 4),
             QString::number(vec3->z(), 'g', 4));
  if (auto vec2 = v.getAs<PhVector2f>())
    return QStringLiteral("(%1, %2)")
        .arg(QString::number(vec2->x(), 'g', 4),
             QString::number(vec2->y(), 'g', 4));
  if (auto dt = v.getAs<PhDateTime>())
    return QString::fromStdString(dt->toIso8601());
  if (auto img = v.getAs<PhImage>())
    return QStringLiteral("image %1x%2").arg(img->width()).arg(img->height());
  if (auto t = v.getAs<PhTensor>()) {
    QStringList dims;
    for (int64_t d : t->shape())
      dims << QString::number(d);
    return QStringLiteral("tensor [%1] %2")
        .arg(dims.join(','), QString::fromLatin1(phDTypeName(t->dtype())));
  }
  return QString::fromStdString(v.toString());
}

QVariantList portList(const std::vector<PhGraphPort *> &ports) {
  QVariantList out;
  for (auto *p : ports) {
    QVariantMap m;
    m["id"] = QString::fromStdString(p->getId());
    m["name"] = QString::fromStdString(p->getName());
    m["dataType"] = QString::fromStdString(p->dataType());
    m["kind"] = p->isExec() ? QStringLiteral("exec") : QStringLiteral("data");
    m["value"] = formatPortValue(p->value());
    out.append(m);
  }
  return out;
}

bool hasExecOutput(const PhGraphNode &node) {
  for (auto *port : node.getOutputs())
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

// Addressable objects across all registered scenes for target pickers. This is
// kept outside graph-scene directory generation so the runtime task only reads
// the graph scene it owns.
GraphTargetOptions buildTargetOptions() {
  GraphTargetOptions out;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!ss)
    return out;
  for (const auto &sceneInfo : ss->getSceneInfos()) {
    // Scene is registered by asset path; show a friendly file name instead.
    const QString rawName = QString::fromStdString(sceneInfo.name);
    const QString base = QFileInfo(rawName).completeBaseName();
    const QString prefix = base.isEmpty() ? rawName : base;

    auto runtime = ss->getRuntimeForSceneId(sceneInfo.id);
    if (!runtime)
      continue;
    auto directory = runtime->latestObjectDirectory();
    if (!directory)
      continue;

    for (const auto &entry : directory->objects) {
      const QString type = QString::fromStdString(entry.typeName);
      const QString name = QString::fromStdString(entry.name);
      QVariantMap m;
      const QString objectId = QString::fromStdString(entry.id);
      m["id"] = objectId;
      m["label"] = prefix + " / " + name + " (" + type + ")";
      out.objectOptions.append(m);
      QVariantList properties;
      for (const auto &property : entry.editableProperties)
        properties.append(QString::fromStdString(property));
      out.propertyOptionsByObjectId[objectId] = properties;
    }
  }
  return out;
}

QVariantList targetPropertyNames(const GraphTargetOptions &targetOptions,
                                 const std::string &id) {
  return targetOptions.propertyOptionsByObjectId
      .value(QString::fromStdString(id))
      .toList();
}

bool makeGraphPropertyValue(PhPropertyInfo *prop, const QVariant &value,
                            PhVariant &out) {
  if (!prop)
    return false;
  if (prop->hasMetadata("enum")) {
    out = static_cast<int64_t>(value.toInt());
    return true;
  }

  switch (value.typeId()) {
  case QMetaType::Bool:
    out = value.toBool();
    return true;
  case QMetaType::QString:
    out = value.toString().toStdString();
    return true;
  default:
    out = value.toDouble();
    return true;
  }
}

// Resources (already created in the ResourceServer) matching a refType, as
// {id,name} entries for a resource-reference picker.
QVariantList resourceCandidates(const std::string &typeName) {
  QVariantList out;
  auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return out;
  auto *targetType = PhTypeRegistry::getTypeByName(typeName);
  for (const auto &id : rs->getCreatedIds()) {
    auto resource = rs->getById(id);
    if (!resource)
      continue;
    auto *rt = resource->getTypeInfo();
    if (targetType && rt &&
        (rt == targetType || rt->isDerivedFrom(targetType))) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(resource->getId());
      const auto &nm = resource->getName();
      entry["name"] =
          QString::fromStdString(nm.empty() ? resource->getId() : nm);
      out.append(entry);
    }
  }
  return out;
}

// Editable reflected scalar/enum properties of a node's own type, minus the
// ones the canvas handles directly (position) or that are identity (id/name).
struct NodeParamProperty {
  PhPropertyInfo *property = nullptr;
  void *object = nullptr;
};

bool skipGraphParamBase(PhTypeInfo *type) {
  if (!type)
    return true;
  const std::string &name = type->getName();
  return name == "GraphNode" || name == "SceneObject" || name == "Object";
}

void collectNodeParamProperties(PhTypeInfo *type, void *object,
                                std::vector<NodeParamProperty> &out,
                                std::unordered_set<std::string> &seen) {
  if (!type || !object || skipGraphParamBase(type))
    return;

  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    auto *prop = type->getPropertyAt(i);
    if (!prop)
      continue;
    const std::string name = prop->getName();
    if (!seen.insert(name).second)
      continue;
    out.push_back({prop, object});
  }

  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    auto *base = type->getBaseClassAt(i);
    auto *baseType = base ? base->getType() : nullptr;
    if (!base || !baseType || skipGraphParamBase(baseType))
      continue;
    collectNodeParamProperties(baseType, base->cast(object), out, seen);
  }
}

QVariantList nodeParams(PhGraphNode *node,
                        const GraphTargetOptions &targetOptions) {
  QVariantList out;
  auto *ti = node->getTypeInfo();
  if (!ti)
    return out;

  std::vector<NodeParamProperty> params;
  std::unordered_set<std::string> seen;
  collectNodeParamProperties(ti, node, params, seen);

  // Pre-scan the object-ref value (if any) so a "property" ref can list the
  // settable properties of the currently chosen target.
  std::string objectRefId;
  for (const auto &param : params) {
    auto *prop = param.property;
    if (prop->hasMetadata("ref") &&
        prop->getMetadata("ref").toString() == "object")
      objectRefId = prop->getValue(param.object).toString();
  }

  for (const auto &param : params) {
    auto *prop = param.property;
    const std::string name = prop->getName();
    if (prop->isReadOnly() || name == "id" || name == "name")
      continue;

    // Resource references (PhSharedRef<T>, e.g. a texture): a resource picker.
    if (prop->hasMetadata("refType")) {
      QVariantMap pm;
      pm["name"] = QString::fromStdString(name);
      pm["label"] = QString::fromStdString(name);
      pm["kind"] = "resourceRef";
      const std::string refType = prop->getMetadata("refType").toString();
      pm["refTypeName"] = QString::fromStdString(refType);
      if (auto shared = prop->getValue(param.object).getObjectRef()) {
        auto *obj = static_cast<PhObject *>(shared.get());
        pm["value"] = QString::fromStdString(obj->getId());
        pm["valueName"] = QString::fromStdString(
            obj->getName().empty() ? obj->getId() : obj->getName());
      } else {
        pm["value"] = QString();
        pm["valueName"] = QStringLiteral("None");
      }
      pm["options"] = resourceCandidates(refType);
      out.append(pm);
      continue;
    }

    // Cross-object references: a target object picker, and a picker for that
    // target's settable property.
    if (prop->hasMetadata("ref")) {
      const std::string ref = prop->getMetadata("ref").toString();
      QVariantMap pm;
      pm["name"] = QString::fromStdString(name);
      // Display label: the stored id is an implementation detail of the
      // reference UI, so drop a trailing "Id" (targetId -> target).
      QString label = QString::fromStdString(name);
      if (label.endsWith("Id"))
        label.chop(2);
      pm["label"] = label;
      pm["value"] =
          QString::fromStdString(prop->getValue(param.object).toString());
      if (ref == "object") {
        pm["kind"] = "objectRef";
        pm["options"] = targetOptions.objectOptions;
      } else {
        pm["kind"] = "propertyRef";
        pm["options"] = targetPropertyNames(targetOptions, objectRefId);
      }
      out.append(pm);
      continue;
    }

    // Enums are registered separately and linked via "enum" metadata (the
    // property itself is stored as an int, matching the codebase convention).
    PhEnumInfo *enumInfo = nullptr;
    if (prop->hasMetadata("enum"))
      enumInfo = PhTypeRegistry::getEnumInfoByName(
          prop->getMetadata("enum").toString());
    PhVariant v = prop->getValue(param.object);

    QVariantMap pm;
    pm["name"] = QString::fromStdString(name);
    // What this row's widget needs from a sibling (PhMeta::WidgetSource): the
    // pin picker's device. Read out of the same param list, so the node body
    // and the property panel offer the same pins.
    if (prop->hasMetadata(PhMeta::WidgetSource)) {
      const std::string sourceName =
          prop->getMetadata(PhMeta::WidgetSource).toString();
      for (const auto &sibling : params)
        if (sibling.property->getName() == sourceName)
          pm["widgetSource"] = QString::fromStdString(
              sibling.property->getValue(sibling.object).toString());
    }
    if (enumInfo) {
      pm["kind"] = "enum";
      pm["value"] = static_cast<int>(v.toInteger());
      QVariantList options;
      for (const auto &enumValue : enumInfo->getValues())
        options.append(QString::fromStdString(enumValue.getName()));
      pm["options"] = options;
    } else if (v.isInteger()) {
      const bool isGpioPin =
          prop->hasMetadata("widget") &&
          prop->getMetadata("widget").toString() == "gpioPin";
      pm["kind"] = isGpioPin ? "gpioPin" : "number";
      if (!isGpioPin)
        pm["integer"] = true;
      pm["value"] = static_cast<int>(v.toInteger());
    } else if (v.isReal()) {
      pm["kind"] = "number";
      pm["integer"] = false;
      pm["value"] = v.toReal();
    } else if (v.isBool()) {
      pm["kind"] = "bool";
      pm["value"] = v.toBool();
    } else if (v.isString()) {
      pm["value"] = QString::fromStdString(v.toString());
      // File-path properties get a browse field instead of a plain text edit.
      if (prop->hasMetadata("widget") &&
          prop->getMetadata("widget").toString() == "path") {
        pm["kind"] = "path";
        pm["pathMode"] = prop->hasMetadata("pathMode")
                             ? QString::fromStdString(
                                   prop->getMetadata("pathMode").toString())
                             : QStringLiteral("open");
        pm["pathFilter"] = prop->hasMetadata("pathFilter")
                               ? QString::fromStdString(
                                     prop->getMetadata("pathFilter").toString())
                               : QString();
      } else if (prop->hasMetadata("widget") &&
                 prop->getMetadata("widget").toString() == "peripheralDevice") {
        pm["kind"] = "peripheralDevice";
      } else {
        pm["kind"] = "string";
      }
    } else {
      continue;
    }
    out.append(pm);
  }
  return out;
}

// Friendly type label from a reflected node type name: drop the "Ph" prefix and
// "Node" suffix, then split camelCase into words (PhSetPropertyNode -> "Set
// Property"). Used as a subtitle so a renamed node still shows its kind.
QString nodeTypeLabel(const QString &typeName) {
  QString s = typeName;
  if (s.startsWith("Ph"))
    s = s.mid(2);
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

QVariantList buildNodeSnapshot(PhGraphContainer &container,
                               const GraphTargetOptions &targetOptions) {
  QVariantList out;
  for (auto *n : container.getNodes()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(n->getId());
    m["name"] = QString::fromStdString(n->getName());
    if (auto *ti = n->getTypeInfo()) {
      const QString type = QString::fromStdString(ti->getName());
      m["type"] = type;
      m["typeLabel"] = nodeTypeLabel(type);
    }

    // A node whose class is gone -- its script asset was deleted, or the file
    // stopped compiling. It keeps its place and its wires so that undoing the
    // delete brings it back whole, which only works if the canvas says the node
    // is broken rather than drawing it as an ordinary empty one.
    const PhScriptHost *host = n->scriptHost();
    m["scriptMissing"] = host && host->scriptMissing();
    // What the node runs, and whether the code is on the node itself: an
    // embedded script has no asset to open, so the menu is the only way in.
    m["scriptClass"] =
        host && !host->scriptSource().empty()
            ? QString::fromStdString(host->scriptClassName().empty()
                                         ? host->scriptClass()
                                         : host->scriptClassName())
            : QString();
    m["scriptEmbedded"] =
        host && host->scriptMode() == PhScriptSourceMode::Embedded;
    // Whether a script could be put on it at all: only a node kind scripts are
    // allowed to extend, which a native kind (MathNode) is not.
    m["scriptable"] = n->getTypeInfo() &&
                      PhScriptType::isAllowedBase(n->getTypeInfo()->getName());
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
    m["isGroup"] = dynamic_cast<PhGroupNode *>(n) != nullptr;
    if (auto *anchor = dynamic_cast<PhGraphInterfaceNode *>(n)) {
      m["isAnchor"] = true;
      m["anchorSide"] = anchor->isOutputSide() ? QStringLiteral("output")
                                               : QStringLiteral("input");
    } else {
      m["isAnchor"] = false;
    }
    m["x"] = n->position().x();
    m["y"] = n->position().y();
    m["width"] = n->width();
    m["locked"] = n->isLockedInHierarchy();
    m["inputs"] = portList(n->getInputs());
    m["outputs"] = portList(n->getOutputs());
    m["executionPolicy"] = executionPolicyName(n->executionPolicy());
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
    m["params"] = nodeParams(n, targetOptions);
    out.append(m);
  }
  return out;
}

QVariantMap buildPortValuesSnapshot(PhGraphContainer &container) {
  QVariantMap out;
  for (auto *n : container.getNodes())
    for (auto *p : n->getAllPorts()) {
      const QString v = formatPortValue(p->value());
      if (!v.isEmpty())
        out[QString::fromStdString(p->getId())] = v;
    }
  return out;
}

PhPreviewFrames buildPreviewFrames(PhGraphContainer &container) {
  PhPreviewFrames out;
  for (auto *n : container.getNodes())
    if (auto *preview = dynamic_cast<PhImagePreviewNode *>(n))
      if (auto image = preview->image())
        out.emplace_back(preview->getId(), std::move(image));
  return out;
}

QVariantList buildConnectionSnapshot(PhGraphContainer &container) {
  QVariantList out;
  for (auto *c : container.getConnections()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(c->getId());
    m["from"] = QString::fromStdString(c->fromPortId());
    m["to"] = QString::fromStdString(c->toPortId());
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
      [guard, groupId, currentId](PhGraphScene &scene) {
        auto *container = scene.containerForGroup(currentId);
        const bool isGroup = container && dynamic_cast<PhGroupNode *>(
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

void PhGraphModel::setCanvasSelection(const QStringList &ids) {
  _canvasSelection = ids;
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
      runSceneTask([cs = _cs, groupId, nodeIds](PhGraphScene &scene) {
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
      runSceneTask([cs = _cs, containerId, targetId](PhGraphScene &scene) {
        auto *container = scene.containerForGroup(containerId);
        if (!container ||
            !dynamic_cast<PhGroupNode *>(container->findNode(targetId)))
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
  const bool synchronized =
      runSceneTask([cs = _cs, groupId, direction, slotName, dataType,
                    kind](PhGraphScene &scene) {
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
  const bool synchronized = runSceneTask([cs = _cs, groupId, pid, newName,
                                          newType, kind](PhGraphScene &scene) {
    auto *group = dynamic_cast<PhGroupNode *>(scene.findNodeRecursive(groupId));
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
      runSceneTask([cs = _cs, groupId, pid](PhGraphScene &scene) {
        auto *group =
            dynamic_cast<PhGroupNode *>(scene.findNodeRecursive(groupId));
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

void PhGraphModel::saveGroupPrefab(const QString &id, const QString &path) {
  if (!hasCurrentGraphScene() || path.isEmpty())
    return;
  const std::string nodeId = id.toStdString();
  const std::string filePath = path.toStdString();
  runSceneTask(
      [nodeId, filePath](PhGraphScene &scene) {
        if (auto *group =
                dynamic_cast<PhGroupNode *>(scene.findNodeRecursive(nodeId)))
          PhGraphArchive::savePrefab(*group, filePath);
      },
      false);
}

QString PhGraphModel::addPrefabInstance(const QString &path, qreal x, qreal y) {
  if (!hasCurrentGraphScene() || path.isEmpty())
    return {};
  auto node = PhGraphArchive::instantiatePrefab(path.toStdString());
  if (!node)
    return {};
  node->setPosition({static_cast<float>(x), static_cast<float>(y)});
  const QString nodeId = QString::fromStdString(node->getId());
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized = runSceneTask(
      [cs = _cs, node = std::move(node), groupId](PhGraphScene &scene) mutable {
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

QVariantList PhGraphModel::nodes() const { return _nodesSnapshot; }

QVariantMap PhGraphModel::portValues() const { return _portValuesSnapshot; }

QVariantMap PhGraphModel::nodePreviews() const { return _nodePreviewsSnapshot; }

QVariantList PhGraphModel::connections() const { return _connectionsSnapshot; }

QStringList PhGraphModel::nodeCatalog() const {
  // The PhGraphNode base itself is excluded: a port-less node is useless.
  QStringList out;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("GraphNode");
  if (!base)
    return out;
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base)) {
    // Interface anchors are managed by their group, never added directly.
    if (ti->getName() == "GraphInterfaceNode")
      continue;
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      out << QString::fromStdString(ti->getName());
  }
  out.removeDuplicates();
  return out;
}

QString PhGraphModel::addNode(const QString &typeName, qreal x, qreal y) {
  if (!hasCurrentGraphScene())
    return {};

  std::shared_ptr<PhGraphNode> node;
  if (PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName.toStdString())) {
    PhVariant v = ti->create(std::vector<PhVariant>{});
    if (auto sp = v.getObjectRef())
      node = std::static_pointer_cast<PhGraphNode>(sp);
  }
  if (!node)
    node = std::make_shared<PhGraphNode>(typeName.toStdString());

  // Base nodes ship without ports; give them a connectable default pair. Groups
  // are the exception: their ports are the interface slots the user adds.
  if (node->getAllPorts().empty() && !dynamic_cast<PhGroupNode *>(node.get())) {
    node->addInput("in");
    node->addOutput("out");
  }
  node->setPosition({static_cast<float>(x), static_cast<float>(y)});

  const QString nodeId = QString::fromStdString(node->getId());
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized = runSceneTask(
      [cs = _cs, node = std::move(node), groupId](PhGraphScene &scene) mutable {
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

void PhGraphModel::removeNode(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, nodeId, groupId](PhGraphScene &scene) {
        auto *container = scene.containerForGroup(groupId);
        auto *node = container ? container->findNode(nodeId) : nullptr;
        // Interface anchors are structural and cannot be deleted on their own.
        if (!node || node->isLockedInHierarchy() ||
            dynamic_cast<PhGraphInterfaceNode *>(node))
          return;
        if (cs)
          cs->execute(std::make_unique<PhRemoveGraphNodeCommand>(&scene, node,
                                                                 groupId));
        else
          scene.removeNodeFromGroup(groupId, node);
      });
  if (synchronized)
    refresh();
}

void PhGraphModel::setNodePosition(const QString &id, qreal x, qreal y) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const auto position = std::make_shared<PhVector2f>(static_cast<float>(x),
                                                     static_cast<float>(y));
  applyGraphPropertyEdit(
      [nodeId,
       position](PhGraphScene &scene) -> std::optional<PhScenePropertyEdit> {
        auto *node = scene.findNodeRecursive(nodeId);
        if (!node)
          return std::nullopt;
        return PhScenePropertyEdit{PhRef<PhObject>(node), "position",
                                   PhVariant(position)};
      });
}

void PhGraphModel::setNodeProperty(const QString &id, const QString &name,
                                   const QVariant &value) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const std::string propertyName = name.toStdString();
  applyGraphPropertyEdit([nodeId, propertyName,
                          value](PhGraphScene &scene) mutable
                             -> std::optional<PhScenePropertyEdit> {
    auto *node = scene.findNodeRecursive(nodeId);
    auto *ti = node ? node->getTypeInfo() : nullptr;
    void *resolved = node;
    auto *prop = ti ? ti->findProperty(propertyName, node, &resolved) : nullptr;
    PhVariant pv;
    if (!prop || prop->isReadOnly() || !makeGraphPropertyValue(prop, value, pv))
      return std::nullopt;
    return PhScenePropertyEdit{PhRef<PhObject>(node), propertyName,
                               std::move(pv)};
  });
}

void PhGraphModel::setNodeResourceProperty(const QString &id,
                                           const QString &name,
                                           const QString &resourceId) {
  if (!hasCurrentGraphScene())
    return;
  // Resolve the picked resource up front (ResourceServer is shared); a cleared
  // selection (empty id) assigns null.
  auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  std::shared_ptr<PhResource> resource =
      rs && !resourceId.isEmpty() ? rs->getById(resourceId.toStdString())
                                  : nullptr;
  if (!resourceId.isEmpty() && !resource)
    return;

  const std::string nodeId = id.toStdString();
  const std::string propertyName = name.toStdString();
  applyGraphPropertyEdit([nodeId, propertyName, resource](PhGraphScene &scene)
                             -> std::optional<PhScenePropertyEdit> {
    auto *node = scene.findNodeRecursive(nodeId);
    auto *ti = node ? node->getTypeInfo() : nullptr;
    void *resolved = node;
    auto *prop = ti ? ti->findProperty(propertyName, node, &resolved) : nullptr;
    if (!prop || prop->isReadOnly())
      return std::nullopt;
    auto *propType = prop->getType();
    const std::type_info *valueType =
        propType ? &propType->getTypeInfo()
                 : (resource ? &typeid(*resource) : nullptr);
    return PhScenePropertyEdit{
        PhRef<PhObject>(node), propertyName,
        PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                                 valueType)};
  });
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

void PhGraphModel::beginNodeDrag() {
  if (!_cs)
    return;
  // Posted as a runtime task so it is ordered before the property-edit flushes
  // (which run in tasks on the runtime thread). While the group is open, each
  // per-node PhSetPropertyCommand is folded into it instead of the history.
  if (auto runtime = runtimeForScene()) {
    PhCommandServer *cs = _cs;
    runtime->postTask([cs](PhScene &) { cs->beginGroup("Move Nodes"); });
    if (!runtime->isThreaded())
      runtime->flush();
  }
}

void PhGraphModel::endNodeDrag() {
  if (!_cs)
    return;
  if (auto runtime = runtimeForScene()) {
    PhCommandServer *cs = _cs;
    runtime->postTask([cs](PhScene &) { cs->endGroup(); });
    if (!runtime->isThreaded())
      runtime->flush();
  }
}

void PhGraphModel::process() {
  if (!hasCurrentGraphScene())
    return;
  const bool synchronized =
      runSceneTask([](PhGraphScene &scene) { scene.process(); });
  if (synchronized)
    refresh();
}

void PhGraphModel::executeNode(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const bool synchronized = runSceneTask([nodeId](PhGraphScene &scene) {
    scene.processNode(scene.findNodeRecursive(nodeId));
  });
  if (synchronized)
    refresh();
}

bool PhGraphModel::connectPorts(const QString &fromPortId,
                                const QString &toPortId) {
  if (!hasCurrentGraphScene())
    return false;
  const std::string fromId = fromPortId.toStdString();
  const std::string toId = toPortId.toStdString();
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, fromId, toId, groupId](PhGraphScene &scene) {
        auto *from = scene.findPort(fromId);
        auto *to = scene.findPort(toId);
        if (!from || !to)
          return;
        // Cannot rewire a locked node.
        for (auto *p : {from, to})
          if (auto *n = p->getNode(); n && n->isLockedInHierarchy())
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

void PhGraphModel::removeConnection(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string connectionId = id.toStdString();
  const std::string groupId = currentGroupId().toStdString();
  const bool synchronized = runSceneTask([cs = _cs, connectionId,
                                          groupId](PhGraphScene &scene) {
    auto *container = scene.containerForGroup(groupId);
    if (!container)
      return;
    for (auto *connection : container->getConnections()) {
      if (connection->getId() != connectionId)
        continue;
      // Cannot remove a connection touching a locked node.
      for (auto *p : {connection->fromPort(), connection->toPort()})
        if (auto *n = p ? p->getNode() : nullptr; n && n->isLockedInHierarchy())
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

#include "PhGraphModel.hpp"
#include "PhLiveImageProvider.hpp"

#include <PhAddGraphNodeCommand.hpp>
#include <PhAsyncGraphNode.hpp>
#include <PhBaseClassInfo.hpp>
#include <PhCommandServer.hpp>
#include <PhConnectGraphCommand.hpp>
#include <PhDateTime.hpp>
#include <PhDisconnectGraphCommand.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhGraphConnection.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhImage.hpp>
#include <PhImagePreviewNode.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhRef.hpp>
#include <PhRemoveGraphNodeCommand.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>

#include <QCursor>
#include <QFileInfo>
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
QVariantList buildNodeSnapshot(PhGraphScene &scene,
                               const GraphTargetOptions &targetOptions);
QVariantMap buildPortValuesSnapshot(PhGraphScene &scene);
QVariantList buildConnectionSnapshot(PhGraphScene &scene);
QString nodeTypeLabel(const QString &typeName);

using PhPreviewFrames =
    std::vector<std::pair<std::string, std::shared_ptr<const PhImage>>>;
PhPreviewFrames buildPreviewFrames(PhGraphScene &scene);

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

  auto apply = [this, emitChanged](QVariantList nodes, QVariantList connections,
                                   QVariantMap portValues) {
    _nodesSnapshot = std::move(nodes);
    _connectionsSnapshot = std::move(connections);
    _portValuesSnapshot = std::move(portValues);
    if (emitChanged)
      emit graphChanged();
    emit portValuesChanged();
  };

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantList nodes;
      QVariantList connections;
      QVariantMap portValues;
      runtime->runTaskSync([&nodes, &connections, &portValues,
                            targetOptions](PhScene &scene) mutable {
        if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
          return;
        auto &graph = static_cast<PhGraphScene &>(scene);
        nodes = buildNodeSnapshot(graph, targetOptions);
        connections = buildConnectionSnapshot(graph);
        portValues = buildPortValuesSnapshot(graph);
      });
      apply(std::move(nodes), std::move(connections), std::move(portValues));
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask(
        [guard, sceneId, emitChanged,
         targetOptions = std::move(targetOptions)](PhScene &scene) mutable {
          if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
            return;
          auto &graph = static_cast<PhGraphScene &>(scene);
          QVariantList nodes = buildNodeSnapshot(graph, targetOptions);
          QVariantList connections = buildConnectionSnapshot(graph);
          QVariantMap portValues = buildPortValuesSnapshot(graph);
          if (!guard)
            return;
          QMetaObject::invokeMethod(
              guard,
              [guard, sceneId, emitChanged, nodes = std::move(nodes),
               connections = std::move(connections),
               portValues = std::move(portValues)]() mutable {
                if (!guard || guard->_sceneId != sceneId)
                  return;
                guard->_nodesSnapshot = std::move(nodes);
                guard->_connectionsSnapshot = std::move(connections);
                guard->_portValuesSnapshot = std::move(portValues);
                if (emitChanged)
                  emit guard->graphChanged();
                emit guard->portValuesChanged();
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

  if (auto runtime = runtimeForScene()) {
    if (!runtime->isThreaded()) {
      QVariantMap values;
      PhPreviewFrames frames;
      runtime->runTaskSync([&values, &frames](PhScene &scene) {
        if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
          return;
        values = buildPortValuesSnapshot(static_cast<PhGraphScene &>(scene));
        frames = buildPreviewFrames(static_cast<PhGraphScene &>(scene));
      });
      _portValuesSnapshot = std::move(values);
      emit portValuesChanged();
      applyNodePreviews(frames);
      return;
    }

    QPointer<PhGraphModel> guard(this);
    const std::string sceneId = _sceneId;
    runtime->postTask([guard, sceneId](PhScene &scene) {
      if (scene.getSceneType() != PhScene::SceneType::SceneGraph)
        return;
      QVariantMap values =
          buildPortValuesSnapshot(static_cast<PhGraphScene &>(scene));
      PhPreviewFrames frames =
          buildPreviewFrames(static_cast<PhGraphScene &>(scene));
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
  if (_selection)
    connect(_selection, &PhSelectionModel::changed, this,
            &PhGraphModel::reflectSelection);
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
        const bool found = graph.findNode(nodeId) != nullptr;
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
  for (const auto &v : _nodesSnapshot) {
    const auto m = v.toMap();
    if (m.value("id").toString() == id) {
      locked = m.value("locked").toBool();
      break;
    }
  }
  QMenu menu(parent);
  menu.addAction(tr("Execute Node"), this, [this, id] { executeNode(id); });
  menu.addAction(locked ? tr("Unlock") : tr("Lock"), this, [this, id, locked] {
    const std::string nodeId = id.toStdString();
    applyGraphPropertyEdit(
        [nodeId,
         locked](PhGraphScene &scene) -> std::optional<PhScenePropertyEdit> {
          auto *node = scene.findNode(nodeId);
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

void PhGraphModel::showAddMenu(qreal worldX, qreal worldY) {
  auto *parent = qobject_cast<QWidget *>(this->parent());
  QMenu menu(parent);

  // Group node types into submenus by their reflected "category" metadata
  // (nodes/plugins self-declare via type_meta("category", ...)). Uncategorized
  // types fall into "Other".
  std::map<QString, QStringList> byCategory;
  for (const QString &type : nodeCatalog()) {
    QString category = QStringLiteral("Other");
    if (auto *ti = PhTypeRegistry::getTypeByName(type.toStdString()))
      if (ti->hasMetadata("category"))
        category =
            QString::fromStdString(ti->getMetadata("category").toString());
    byCategory[category].append(type);
  }

  // Render alphabetically, but keep the catch-all "Other" submenu last.
  auto appendCategory = [&](const QString &category, QStringList types) {
    std::sort(
        types.begin(), types.end(), [](const QString &a, const QString &b) {
          return nodeTypeLabel(a).localeAwareCompare(nodeTypeLabel(b)) < 0;
        });
    QMenu *sub = menu.addMenu(category);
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
    auto *rt = PhTypeRegistry::getType(&typeid(*resource));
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
  return name == "PhGraphNode" || name == "PhSceneObject" || name == "PhObject";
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
  auto *ti = PhTypeRegistry::getType(&typeid(*node));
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
    if (enumInfo) {
      pm["kind"] = "enum";
      pm["value"] = static_cast<int>(v.toInteger());
      QVariantList options;
      for (const auto &[label, _] : enumInfo->getValues())
        options.append(QString::fromStdString(label));
      pm["options"] = options;
    } else if (v.isInteger()) {
      pm["kind"] = "number";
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

QVariantList buildNodeSnapshot(PhGraphScene &scene,
                               const GraphTargetOptions &targetOptions) {
  QVariantList out;
  for (auto *n : scene.getNodes()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(n->getId());
    m["name"] = QString::fromStdString(n->getName());
    if (auto *ti = PhTypeRegistry::getType(&typeid(*n))) {
      const QString type = QString::fromStdString(ti->getName());
      m["type"] = type;
      m["typeLabel"] = nodeTypeLabel(type);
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

QVariantMap buildPortValuesSnapshot(PhGraphScene &scene) {
  QVariantMap out;
  for (auto *n : scene.getNodes())
    for (auto *p : n->getAllPorts()) {
      const QString v = formatPortValue(p->value());
      if (!v.isEmpty())
        out[QString::fromStdString(p->getId())] = v;
    }
  return out;
}

PhPreviewFrames buildPreviewFrames(PhGraphScene &scene) {
  PhPreviewFrames out;
  for (auto *n : scene.getNodes())
    if (auto *preview = dynamic_cast<PhImagePreviewNode *>(n))
      if (auto image = preview->image())
        out.emplace_back(preview->getId(), std::move(image));
  return out;
}

QVariantList buildConnectionSnapshot(PhGraphScene &scene) {
  QVariantList out;
  for (auto *c : scene.getConnections()) {
    QVariantMap m;
    m["id"] = QString::fromStdString(c->getId());
    m["from"] = QString::fromStdString(c->fromPortId());
    m["to"] = QString::fromStdString(c->toPortId());
    out.append(m);
  }
  return out;
}
} // namespace

QVariantList PhGraphModel::nodes() const { return _nodesSnapshot; }

QVariantMap PhGraphModel::portValues() const { return _portValuesSnapshot; }

QVariantMap PhGraphModel::nodePreviews() const { return _nodePreviewsSnapshot; }

QVariantList PhGraphModel::connections() const { return _connectionsSnapshot; }

QStringList PhGraphModel::nodeCatalog() const {
  // The PhGraphNode base itself is excluded: a port-less node is useless.
  QStringList out;
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhGraphNode");
  if (!base)
    return out;
  for (PhTypeInfo *ti : PhTypeRegistry::getAllDerivedTypes(base))
    if (!ti->isAbstract() && ti->getConstructorCount() > 0)
      out << QString::fromStdString(ti->getName());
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

  // Base nodes ship without ports; give them a connectable default pair.
  if (node->getAllPorts().empty()) {
    node->addInput("in");
    node->addOutput("out");
  }
  node->setPosition({static_cast<float>(x), static_cast<float>(y)});

  const QString nodeId = QString::fromStdString(node->getId());
  const bool synchronized = runSceneTask(
      [cs = _cs, node = std::move(node)](PhGraphScene &scene) mutable {
        if (!node)
          return;
        if (cs)
          cs->execute(
              std::make_unique<PhAddGraphNodeCommand>(&scene, std::move(node)));
        else
          scene.addNode(std::move(node));
      });

  if (synchronized)
    refresh();
  return nodeId;
}

void PhGraphModel::removeNode(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string nodeId = id.toStdString();
  const bool synchronized =
      runSceneTask([cs = _cs, nodeId](PhGraphScene &scene) {
        auto *node = scene.findNode(nodeId);
        if (!node || node->isLockedInHierarchy())
          return;
        if (cs)
          cs->execute(std::make_unique<PhRemoveGraphNodeCommand>(&scene, node));
        else
          scene.removeNode(node);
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
        auto *node = scene.findNode(nodeId);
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
    auto *node = scene.findNode(nodeId);
    auto *ti = node ? PhTypeRegistry::getType(&typeid(*node)) : nullptr;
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
    auto *node = scene.findNode(nodeId);
    auto *ti = node ? PhTypeRegistry::getType(&typeid(*node)) : nullptr;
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
    scene.processNode(scene.findNode(nodeId));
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
  const bool synchronized = runSceneTask([cs = _cs, fromId,
                                          toId](PhGraphScene &scene) {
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
      cs->execute(std::make_unique<PhConnectGraphCommand>(&scene, from, to));
    else
      scene.connect(from, to);
  });
  if (synchronized)
    refresh();
  return true;
}

void PhGraphModel::removeConnection(const QString &id) {
  if (!hasCurrentGraphScene())
    return;
  const std::string connectionId = id.toStdString();
  const bool synchronized = runSceneTask([cs = _cs,
                                          connectionId](PhGraphScene &scene) {
    for (auto *connection : scene.getConnections()) {
      if (connection->getId() != connectionId)
        continue;
      // Cannot remove a connection touching a locked node.
      for (auto *p : {connection->fromPort(), connection->toPort()})
        if (auto *n = p ? p->getNode() : nullptr; n && n->isLockedInHierarchy())
          return;
      if (cs)
        cs->execute(
            std::make_unique<PhDisconnectGraphCommand>(&scene, connection));
      else
        scene.removeConnection(connection);
      return;
    }
  });
  if (synchronized)
    refresh();
}

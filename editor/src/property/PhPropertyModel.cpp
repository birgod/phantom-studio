#include "PhPropertyModel.hpp"
#include <PhAddComponentCommand.hpp>
#include <PhAssetServer.hpp>
#include <PhColor.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponent3d.hpp>
#include <PhContainerInfo.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhMath.hpp>
#include <PhNode3d.hpp>
#include <PhNodePreset.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhQuaternion.hpp>
#include <PhRemoveComponentCommand.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTransform.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <QAction>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <optional>
#include <unordered_set>

namespace {
QVariantList phReflectedPropertiesFor(PhObject *object, PhTypeInfo *typeInfo);
QVariantList phReflectedProperties(PhObject *object);
bool phVariantFromQVariant(const PhVariant &current, const QVariant &value,
                           PhVariant &outValue);
PhPropertyInfo *phResolveAndConvert(PhObject *target, const std::string &name,
                                    const QVariant &value, PhVariant &out);

// Wrap a native value into a PhVariant matching the reflection convention
// (class types are held by shared_ptr, basic types stored directly).
template <class T> PhVariant phWrap(const T &v) {
  if constexpr (std::is_class_v<T> && !std::is_same_v<T, std::string>)
    return PhVariant(std::make_shared<T>(v));
  else
    return PhVariant(v);
}

} // namespace

PhPropertyModel::PhPropertyModel(QObject *parent) : QObject(parent) {
  // The unified header binds to whatever is selected, so fan every per-kind
  // change signal into a single headerChanged.
  for (auto sig :
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::node2dChanged,
        &PhPropertyModel::objectChanged, &PhPropertyModel::resourceChanged,
        &PhPropertyModel::sceneChanged})
    connect(this, sig, this, &PhPropertyModel::headerChanged);
}

PhPropertyModel::~PhPropertyModel() {
  finishEdit(false);
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
}

void PhPropertyModel::beginEdit() {
  if (auto *scene = sceneForCurrentEdit()) {
    if (auto runtime = runtimeForScene(scene)) {
      _sceneEditSessionScene = scene;
      _sceneEditSessionId = reinterpret_cast<uintptr_t>(this);
      _sceneEditSessionActive = true;
      const bool threaded = runtime->isThreaded();
      runtime->beginPropertyEdit(_sceneEditSessionId);
      if (!threaded)
        runtime->tick();
      return;
    }
  }

  _editSession.begin();
}

void PhPropertyModel::endEdit() { finishEdit(true); }

void PhPropertyModel::finishEdit(bool refreshAfterCommit) {
  if (_sceneEditSessionActive) {
    auto *scene = _sceneEditSessionScene;
    const uint64_t sessionId = _sceneEditSessionId;
    _sceneEditSessionActive = false;
    _sceneEditSessionScene = nullptr;
    _sceneEditSessionId = 0;
    if (auto runtime = runtimeForScene(scene)) {
      QPointer<PhPropertyModel> guard(this);
      const bool threaded = runtime->isThreaded();
      runtime->endPropertyEdit(sessionId, _cs);
      if (refreshAfterCommit) {
        if (threaded) {
          runtime->postTask([guard](PhScene &) {
            if (guard)
              QMetaObject::invokeMethod(
                  guard,
                  [guard]() {
                    if (guard)
                      guard->refreshSelection();
                  },
                  Qt::QueuedConnection);
          });
        } else {
          runtime->tick();
          refreshSelection();
        }
      } else if (!threaded) {
        runtime->tick();
      }
      return;
    }
  }

  if (_editSession.active())
    _editSession.end(_cs);
}

void PhPropertyModel::applyProperty(PhObject *target, std::string name,
                                    PhVariant value) {
  if (target) {
    if (auto *scene = sceneForTarget(target); scene) {
      if (auto runtime = runtimeForScene(scene)) {
        const bool threaded = runtime->isThreaded();
        const uint64_t sessionId =
            _sceneEditSessionActive && _sceneEditSessionScene == scene
                ? _sceneEditSessionId
                : 0;
        runtime->applyPropertyEdit(sessionId, PhRef<PhObject>(target),
                                   std::move(name), std::move(value), _cs);
        if (threaded) {
          QPointer<PhPropertyModel> guard(this);
          runtime->postTask([guard](PhScene &) {
            if (guard)
              QMetaObject::invokeMethod(
                  guard,
                  [guard]() {
                    if (guard)
                      guard->refreshSelection();
                  },
                  Qt::QueuedConnection);
          });
        } else {
          runtime->tick();
        }
        return;
      }
    }
  }

  _editSession.apply(_cs, target, std::move(name), std::move(value));
}

PhScene *PhPropertyModel::sceneForCurrentEdit() const {
  if (_node)
    return _node->getScene();
  if (_node2d)
    return _node2d->getScene();
  if (_objectScene)
    return _objectScene;
  if (_scene)
    return _scene;
  return nullptr;
}

PhScene *PhPropertyModel::sceneForTarget(PhObject *target) const {
  if (!target)
    return nullptr;
  if (target == _scene)
    return _scene;
  if (target == _object)
    return _objectScene;
  if (auto *node = dynamic_cast<PhNode3d *>(target))
    return node->getScene();
  if (auto *node = dynamic_cast<PhNode2d *>(target))
    return node->getScene();
  if (auto *component = dynamic_cast<PhComponent3d *>(target))
    return component->getNode() ? component->getNode()->getScene() : nullptr;
  if (auto *component = dynamic_cast<PhComponent2d *>(target))
    return component->getNode() ? component->getNode()->getScene() : nullptr;
  return nullptr;
}

std::shared_ptr<PhSceneRuntime>
PhPropertyModel::runtimeForScene(PhScene *scene) const {
  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return sceneServer ? sceneServer->getRuntimeForScene(scene) : nullptr;
}

void PhPropertyModel::postSceneMutationTask(PhScene *scene,
                                            std::function<void(PhScene &)> task,
                                            std::function<void()> refresh) {
  if (!scene || !task)
    return;

  if (auto runtime = runtimeForScene(scene)) {
    QPointer<PhPropertyModel> guard(this);
    const bool threaded = runtime->isThreaded();
    runtime->postTask([task = std::move(task), refresh = std::move(refresh),
                       guard, threaded](PhScene &runtimeScene) {
      task(runtimeScene);
      if (threaded && guard && refresh)
        QMetaObject::invokeMethod(
            guard,
            [guard, refresh]() {
              if (guard)
                refresh();
            },
            Qt::QueuedConnection);
    });
    if (!threaded) {
      runtime->tick();
      if (refresh)
        refresh();
    }
    return;
  }

  task(*scene);
  if (refresh)
    refresh();
}

void PhPropertyModel::postSceneLifecycleTask(
    PhScene *scene, std::function<void(PhScene &)> task) {
  if (!scene || !task)
    return;

  if (auto runtime = runtimeForScene(scene)) {
    QPointer<PhPropertyModel> guard(this);
    const bool threaded = runtime->isThreaded();
    runtime->postTask(
        [task = std::move(task), guard, threaded](PhScene &runtimeScene) {
          task(runtimeScene);
          if (threaded && guard)
            QMetaObject::invokeMethod(
                guard,
                [guard]() {
                  if (guard)
                    emit guard->sceneChanged();
                },
                Qt::QueuedConnection);
        });
    if (!threaded) {
      runtime->tick();
      emit sceneChanged();
    }
    return;
  }

  task(*scene);
  emit sceneChanged();
}

void PhPropertyModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhPropertyModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }
void PhPropertyModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->removeHistoryChangedCallback(_historyCallbackId);

  _cs = cs;
  _historyCallbackId = 0;

  if (_cs) {
    QPointer<PhPropertyModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      if (guard)
        QMetaObject::invokeMethod(
            guard,
            [guard]() {
              if (guard)
                guard->_rotCacheValid = false;
            },
            Qt::QueuedConnection);
    });
  }
}

void PhPropertyModel::setNode(PhNode3d *node) {
  // Clearing an already-clear axis is a no-op: never stomp a sibling inspector
  // that a preceding setX() in the same selection update just set.
  if (_node == node && (!node || (!_node2d && !_resource && !_object)))
    return;
  finishEdit(false);
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode2d = _node2d != nullptr;
  const bool hadResource = _resource != nullptr;
  const bool hadScene = _scene != nullptr;
  const bool hadObject = _object != nullptr;
  _node = node;
  _node2d = nullptr;
  _resource.reset();
  _scene = nullptr;
  _object = nullptr;
  _rotCacheValid = false;
  _revision = _node ? _node->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _nodeRefreshPending = false;
  _node2dRefreshPending = false;
  _resourceRefreshPending = false;
  attachNodePropertyChangeConnection();
  if (hadNode2d)
    emit node2dChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit nodeChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey() const {
  return reinterpret_cast<quintptr>(_node);
}

void PhPropertyModel::clearNodePropertyChangeConnection() {
  if (_node && _nodePropertyChangeConnectionId != 0) {
    _node->disconnectPropertyChanged(_nodePropertyChangeConnectionId);
  }
  _nodePropertyChangeConnectionId = 0;
}

void PhPropertyModel::clearNode2dPropertyChangeConnection() {
  if (_node2d && _node2dPropertyChangeConnectionId != 0) {
    _node2d->disconnectPropertyChanged(_node2dPropertyChangeConnectionId);
  }
  _node2dPropertyChangeConnectionId = 0;
}

void PhPropertyModel::attachNode2dPropertyChangeConnection() {
  if (!_node2d)
    return;

  QPointer<PhPropertyModel> guard(this);
  _node2dPropertyChangeConnectionId =
      _node2d->onPropertyChanged([guard](const PhPropertyChangeEvent &event) {
        if (!guard)
          return;

        auto *changedObject = event.object;
        const auto revision = event.revision;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject, revision]() {
              if (!guard || guard->_node2d != changedObject)
                return;
              guard->scheduleNode2dRefresh(revision);
            },
            Qt::QueuedConnection);
      });
}

void PhPropertyModel::refreshFromNode2dChange(uint64_t revision) {
  _node2dRefreshPending = false;
  _pendingRevision = revision;
  if (revision <= _revision)
    return;
  _revision = revision;
  emit node2dChanged();
  emit revisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit2d() {
  const uint64_t objectRevision = _node2d ? _node2d->getPropertyRevision() : 0;
  refreshFromNode2dChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::scheduleNode2dRefresh(uint64_t revision) {
  if (revision <= _revision)
    return;
  _pendingRevision = std::max(_pendingRevision, revision);
  if (_node2dRefreshPending)
    return;

  _node2dRefreshPending = true;
  QMetaObject::invokeMethod(
      this, [this]() { refreshFromNode2dChange(_pendingRevision); },
      Qt::QueuedConnection);
}

void PhPropertyModel::clearResourcePropertyChangeConnection() {
  if (_resource && _resourcePropertyChangeConnectionId != 0) {
    _resource->disconnectPropertyChanged(_resourcePropertyChangeConnectionId);
  }
  _resourcePropertyChangeConnectionId = 0;
}

void PhPropertyModel::attachNodePropertyChangeConnection() {
  if (!_node) {
    return;
  }

  QPointer<PhPropertyModel> guard(this);
  _nodePropertyChangeConnectionId =
      _node->onPropertyChanged([guard](const PhPropertyChangeEvent &event) {
        if (!guard) {
          return;
        }

        auto *changedObject = event.object;
        const auto revision = event.revision;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject, revision]() {
              if (!guard || guard->_node != changedObject) {
                return;
              }
              guard->scheduleNodeRefresh(revision);
            },
            Qt::QueuedConnection);
      });
}

void PhPropertyModel::attachResourcePropertyChangeConnection() {
  if (!_resource) {
    return;
  }

  QPointer<PhPropertyModel> guard(this);
  PhResource *resource = _resource.get();
  _resourcePropertyChangeConnectionId =
      resource->onPropertyChanged([guard](const PhPropertyChangeEvent &event) {
        if (!guard) {
          return;
        }

        auto *changedObject = event.object;
        const auto revision = event.revision;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject, revision]() {
              if (!guard || guard->_resource.get() != changedObject) {
                return;
              }
              guard->scheduleResourceRefresh(revision);
            },
            Qt::QueuedConnection);
      });
}

void PhPropertyModel::refreshFromNodeChange(uint64_t revision) {
  _nodeRefreshPending = false;
  _pendingRevision = revision;
  if (revision <= _revision) {
    return;
  }
  _revision = revision;
  refreshRotCache();
  emit nodeChanged();
  emit revisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit() {
  const uint64_t objectRevision = _node ? _node->getPropertyRevision() : 0;
  refreshFromNodeChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::scheduleNodeRefresh(uint64_t revision) {
  if (revision <= _revision)
    return;
  _pendingRevision = std::max(_pendingRevision, revision);
  if (_nodeRefreshPending) {
    return;
  }

  _nodeRefreshPending = true;
  QMetaObject::invokeMethod(
      this, [this]() { refreshFromNodeChange(_pendingRevision); },
      Qt::QueuedConnection);
}

void PhPropertyModel::refreshFromResourceChange(uint64_t revision) {
  _resourceRefreshPending = false;
  _pendingRevision = revision;
  if (revision <= _revision) {
    return;
  }
  _revision = revision;
  emit resourceChanged();
  emit revisionChanged();
}

void PhPropertyModel::refreshFromResourceLocalEdit() {
  const uint64_t objectRevision =
      _resource ? _resource->getPropertyRevision() : 0;
  refreshFromResourceChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::scheduleResourceRefresh(uint64_t revision) {
  if (revision <= _revision)
    return;
  _pendingRevision = std::max(_pendingRevision, revision);
  if (_resourceRefreshPending) {
    return;
  }

  _resourceRefreshPending = true;
  QMetaObject::invokeMethod(
      this, [this]() { refreshFromResourceChange(_pendingRevision); },
      Qt::QueuedConnection);
}

void PhPropertyModel::setResource(std::shared_ptr<PhResource> resource) {
  if (_resource == resource &&
      (!resource || (!_node && !_node2d && !_object))) {
    return;
  }

  finishEdit(false);
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode = _node != nullptr;
  const bool hadNode2d = _node2d != nullptr;
  const bool hadScene = _scene != nullptr;
  const bool hadObject = _object != nullptr;

  _node = nullptr;
  _node2d = nullptr;
  _scene = nullptr;
  _object = nullptr;
  _resourceAssetPath.clear();
  _resource = std::move(resource);
  _rotCacheValid = false;
  _revision = _resource ? _resource->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _nodeRefreshPending = false;
  _node2dRefreshPending = false;
  _resourceRefreshPending = false;
  attachResourcePropertyChangeConnection();

  if (hadNode)
    emit nodeChanged();
  if (hadNode2d)
    emit node2dChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit resourceChanged();
  emit revisionChanged();
}

void PhPropertyModel::setResourceFromAssetPath(const QString &assetPath) {
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (assetPath.isEmpty()) {
    if (_resource)
      setResource(nullptr);
    return;
  }
  if (!as || !rs) {
    setResource(nullptr);
    return;
  }

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset || !asset->isValid()) {
    setResource(nullptr);
    return;
  }

  if (!rs->isCreated(asset->id))
    as->openAsset(assetPath.toStdString(), rs);

  setResource(rs->getById(asset->id));
  _resourceAssetPath =
      assetPath; // setResource() cleared it; restore for header
}

void PhPropertyModel::setScene(PhScene *scene) {
  if (_scene == scene && !_node && !_node2d && !_resource && !_object) {
    emit sceneChanged();
    return;
  }
  finishEdit(false);
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode = _node != nullptr;
  const bool hadNode2d = _node2d != nullptr;
  const bool hadResource = _resource != nullptr;
  const bool hadObject = _object != nullptr;
  _node = nullptr;
  _node2d = nullptr;
  _resource.reset();
  _object = nullptr;
  _scene = scene;
  _rotCacheValid = false;
  if (hadNode)
    emit nodeChanged();
  if (hadNode2d)
    emit node2dChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadObject)
    emit objectChanged();
  emit sceneChanged();
}

QString PhPropertyModel::sceneName() const {
  if (!_scene)
    return {};
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*_scene));
  return typeInfo ? QString::fromStdString(typeInfo->getName())
                  : QString("Scene");
}

void PhPropertyModel::setObject(PhObject *object, PhScene *ownerScene) {
  _objectScene = object ? ownerScene : nullptr;
  if (_object == object)
    return;
  finishEdit(false);
  // Generic object selection is exclusive with the node/resource inspectors,
  // but coexists with the scene section (which carries playback controls).
  const bool hadNode = _node != nullptr;
  const bool hadNode2d = _node2d != nullptr;
  const bool hadResource = _resource != nullptr;
  if (hadNode)
    clearNodePropertyChangeConnection();
  if (hadNode2d)
    clearNode2dPropertyChangeConnection();
  if (hadResource)
    clearResourcePropertyChangeConnection();
  _node = nullptr;
  _node2d = nullptr;
  _resource.reset();
  _object = object;
  if (hadNode)
    emit nodeChanged();
  if (hadNode2d)
    emit node2dChanged();
  if (hadResource)
    emit resourceChanged();
  emit objectChanged();
}

// ── Unified identity header ─────────────────────────────────────────────────

PhPropertyModel::HeaderKind PhPropertyModel::headerKind() const {
  if (_node)
    return HeaderKind::Node3d;
  if (_node2d)
    return HeaderKind::Node2d;
  if (_object)
    return HeaderKind::Object;
  if (_resource)
    return HeaderKind::Resource;
  if (_scene)
    return HeaderKind::Scene;
  return HeaderKind::None;
}

bool PhPropertyModel::hasHeader() const {
  return headerKind() != HeaderKind::None;
}

QString PhPropertyModel::headerIcon() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return "box";
  case HeaderKind::Node2d:
    return "rectangle";
  case HeaderKind::Object:
    return "point";
  case HeaderKind::Scene: {
    const QString t = sceneName();
    if (t.contains("3d", Qt::CaseInsensitive))
      return "cube";
    if (t.contains("Graph", Qt::CaseInsensitive))
      return "binary-tree";
    if (t.contains("2d", Qt::CaseInsensitive))
      return "square";
    return "stack";
  }
  case HeaderKind::Resource: {
    const QString t = resourceTypeName();
    if (t.contains("Texture", Qt::CaseInsensitive))
      return "photo";
    if (t.contains("Mesh", Qt::CaseInsensitive))
      return "vector-triangle";
    if (t.contains("Material", Qt::CaseInsensitive))
      return "sphere";
    if (t.contains("Font", Qt::CaseInsensitive))
      return "typography";
    return "package";
  }
  case HeaderKind::None:
    return {};
  }
  return {};
}

QString PhPropertyModel::headerColor() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return "#569cd6";
  case HeaderKind::Node2d:
    return "#4ec9b0";
  case HeaderKind::Object:
    return "#c586c0";
  case HeaderKind::Scene: {
    const QString t = sceneName();
    if (t.contains("3d", Qt::CaseInsensitive))
      return "#569cd6";
    if (t.contains("Graph", Qt::CaseInsensitive))
      return "#c586c0";
    if (t.contains("2d", Qt::CaseInsensitive))
      return "#4ec9b0";
    return "#858585";
  }
  case HeaderKind::Resource:
  case HeaderKind::None:
    return "#858585";
  }
  return "#858585";
}

QString PhPropertyModel::headerSceneName() const {
  PhScene *scene = nullptr;
  switch (headerKind()) {
  case HeaderKind::Node3d:
    scene = _node->getScene();
    break;
  case HeaderKind::Node2d:
    scene = _node2d->getScene();
    break;
  case HeaderKind::Object:
    scene = _objectScene;
    break;
  default:
    break;
  }
  return scene ? QString::fromStdString(scene->getName()) : QString();
}

QString PhPropertyModel::headerTypeName() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return "3D Node";
  case HeaderKind::Node2d:
    return "2D Node";
  case HeaderKind::Object:
    return objectTypeName();
  case HeaderKind::Resource:
    return resourceTypeName();
  case HeaderKind::Scene:
    return sceneName();
  case HeaderKind::None:
    return {};
  }
  return {};
}

QString PhPropertyModel::headerName() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return name();
  case HeaderKind::Node2d:
    return name2d();
  case HeaderKind::Object:
    return objectRawName();
  case HeaderKind::Resource:
    return resourceName();
  case HeaderKind::Scene:
    return _scene ? QString::fromStdString(_scene->getName()) : QString();
  case HeaderKind::None:
    return {};
  }
  return {};
}

PhObject *PhPropertyModel::headerTarget() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return _node;
  case HeaderKind::Node2d:
    return _node2d;
  case HeaderKind::Object:
    return _object;
  default:
    return nullptr; // scene/resource names are owned by the asset
  }
}

void PhPropertyModel::applyHeaderProperty(std::string name, PhVariant value) {
  PhObject *target = headerTarget();
  if (!target)
    return;
  applyProperty(target, std::move(name), std::move(value));
  switch (headerKind()) {
  case HeaderKind::Node3d:
    refreshFromLocalEdit();
    break;
  case HeaderKind::Node2d:
    refreshFromLocalEdit2d();
    break;
  case HeaderKind::Object:
    emit objectChanged();
    break;
  default:
    break;
  }
}

void PhPropertyModel::setHeaderName(const QString &name) {
  applyHeaderProperty("name", PhVariant(name.toStdString()));
}

bool PhPropertyModel::headerNameEditable() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
  case HeaderKind::Node2d:
  case HeaderKind::Object:
    return true;
  default:
    return false;
  }
}

bool PhPropertyModel::headerHasActive() const {
  const auto k = headerKind();
  return k == HeaderKind::Node3d || k == HeaderKind::Node2d;
}

bool PhPropertyModel::headerActive() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return active();
  case HeaderKind::Node2d:
    return active2d();
  default:
    return false;
  }
}

void PhPropertyModel::setHeaderActive(bool active) {
  applyHeaderProperty("active", PhVariant(active));
}

bool PhPropertyModel::headerHasTag() const {
  const auto k = headerKind();
  return k == HeaderKind::Node3d || k == HeaderKind::Node2d;
}

QString PhPropertyModel::headerTag() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return tag();
  case HeaderKind::Node2d:
    return tag2d();
  default:
    return {};
  }
}

void PhPropertyModel::setHeaderTag(const QString &tag) {
  applyHeaderProperty("tag", PhVariant(tag.toStdString()));
}

bool PhPropertyModel::headerHasAssetPath() const {
  return headerKind() == HeaderKind::Resource && !_resourceAssetPath.isEmpty();
}

QString PhPropertyModel::headerAssetPath() const {
  return headerHasAssetPath() ? _resourceAssetPath : QString();
}

void PhPropertyModel::refreshHeader() { emit headerChanged(); }

void PhPropertyModel::refreshSelection() {
  if (_node)
    emit nodeChanged();
  if (_node2d)
    emit node2dChanged();
  if (_object)
    emit objectChanged();
  if (_resource)
    emit resourceChanged();
}

void PhPropertyModel::revealAssetPath() {
  if (_resourceAssetPath.isEmpty())
    return;
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!as)
    return;
  QString path = _resourceAssetPath;
  const int hash = path.indexOf('#'); // strip subresource fragment
  if (hash >= 0)
    path = path.left(hash);
  const PhAsset *asset = as->getByPath(path.toStdString());
  if (!asset)
    return;
  const QString src =
      QString::fromStdString(PhAssetServer::resolveSource(*asset));
  QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(src).absolutePath()));
}

QString PhPropertyModel::objectName() const {
  if (!_object)
    return {};
  return _object->getName().empty()
             ? objectTypeName()
             : QString::fromStdString(_object->getName());
}

QString PhPropertyModel::objectRawName() const {
  return _object ? QString::fromStdString(_object->getName()) : QString();
}

QString PhPropertyModel::objectTypeName() const {
  if (!_object)
    return {};
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*_object));
  return typeInfo ? QString::fromStdString(typeInfo->getName())
                  : QString("Object");
}

QVariantList PhPropertyModel::objectProperties() const {
  return _object ? phReflectedProperties(_object) : QVariantList{};
}

void PhPropertyModel::setObjectProperty(const QString &name,
                                        const QVariant &value) {
  if (!_object)
    return;
  PhVariant phValue;
  auto *prop = phResolveAndConvert(_object, name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyProperty(_object, name.toStdString(), phValue);
  emit objectChanged();
}

bool PhPropertyModel::sceneRunning() const {
  return _scene && _scene->isRunning();
}

bool PhPropertyModel::scenePaused() const {
  return _scene && _scene->getSceneState() == PhScene::SceneState::Paused;
}

void PhPropertyModel::startScene() {
  if (!_scene)
    return;

  if (_scene->getSceneState() == PhScene::SceneState::Paused) {
    postSceneLifecycleTask(_scene, [](PhScene &scene) { scene.resume(); });
    return;
  }

  if (auto runtime = runtimeForScene(_scene)) {
    runtime->start();
    emit sceneChanged();
    return;
  }

  postSceneLifecycleTask(_scene, [](PhScene &scene) { scene.start(); });
}

void PhPropertyModel::stopScene() {
  if (!_scene)
    return;
  if (auto runtime = runtimeForScene(_scene)) {
    runtime->stop();
  } else {
    _scene->stop();
  }
  emit sceneChanged();
}

void PhPropertyModel::pauseScene() {
  if (!_scene)
    return;

  if (_scene->getSceneState() == PhScene::SceneState::Running) {
    if (auto runtime = runtimeForScene(_scene))
      runtime->pause();
    else
      _scene->pause();
  } else if (_scene->getSceneState() == PhScene::SceneState::Paused) {
    if (auto runtime = runtimeForScene(_scene))
      runtime->resume();
    else
      _scene->resume();
  }

  emit sceneChanged();
}

void PhPropertyModel::stepScene() {
  postSceneLifecycleTask(_scene, [](PhScene &scene) { scene.step(); });
}

// sceneProperties() and setSceneProperty() are defined below the anonymous
// namespace so they can use phVariantTypeName / phVariantToQVariant /
// phVariantFromQVariant.

QString PhPropertyModel::resourceName() const {
  if (!_resource) {
    return {};
  }
  const std::string &name = _resource->getName();
  return QString::fromStdString(name.empty() ? _resource->getId() : name);
}

QString PhPropertyModel::resourceTypeName() const {
  if (!_resource) {
    return {};
  }
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*_resource));
  return typeInfo ? QString::fromStdString(typeInfo->getName())
                  : QString("Unknown");
}

QVariantList PhPropertyModel::resourceProperties() const {
  return phReflectedProperties(_resource.get());
}

quintptr PhPropertyModel::resourceKey() const {
  return reinterpret_cast<quintptr>(_resource.get());
}

void PhPropertyModel::setResourceProperty(const QString &name,
                                          const QVariant &value) {
  if (!_resource)
    return;

  PhVariant phValue;
  auto *prop =
      phResolveAndConvert(_resource.get(), name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyProperty(_resource.get(), name.toStdString(), phValue);
  refreshFromResourceLocalEdit();
}

void PhPropertyModel::setResourceRefProperty(const QString &name,
                                             const QString &objectId) {
  if (assignRefProperty(_resource.get(), name, objectId))
    refreshFromResourceLocalEdit();
}

void PhPropertyModel::setResourceRefPropertyFromAsset(
    const QString &name, const QString &assetPath) {
  if (assignRefPropertyFromAsset(_resource.get(), name, assetPath))
    refreshFromResourceLocalEdit();
}

QString PhPropertyModel::name() const {
  return _node ? QString::fromStdString(_node->getName()) : QString();
}

bool PhPropertyModel::active() const {
  return _node ? _node->isActive() : false;
}

QString PhPropertyModel::tag() const {
  return _node ? QString::fromStdString(_node->getTag()) : QString();
}

float PhPropertyModel::posX() const {
  return _node ? _node->transform().position().x() : 0.0f;
}
void PhPropertyModel::setPosX(float v) {
  if (!_node)
    return;
  auto pos = _node->transform().position();
  const PhVector3f newPos(v, pos.y(), pos.z());
  applyProperty(_node, "position", phWrap(newPos));
  refreshFromLocalEdit();
}
float PhPropertyModel::posY() const {
  return _node ? _node->transform().position().y() : 0.0f;
}
void PhPropertyModel::setPosY(float v) {
  if (!_node)
    return;
  auto pos = _node->transform().position();
  const PhVector3f newPos(pos.x(), v, pos.z());
  applyProperty(_node, "position", phWrap(newPos));
  refreshFromLocalEdit();
}
float PhPropertyModel::posZ() const {
  return _node ? _node->transform().position().z() : 0.0f;
}
void PhPropertyModel::setPosZ(float v) {
  if (!_node)
    return;
  auto pos = _node->transform().position();
  const PhVector3f newPos(pos.x(), pos.y(), v);
  applyProperty(_node, "position", phWrap(newPos));
  refreshFromLocalEdit();
}

float PhPropertyModel::scaleX() const {
  return _node ? _node->transform().scale().x() : 1.0f;
}
void PhPropertyModel::setScaleX(float v) {
  if (!_node)
    return;
  auto s = _node->transform().scale();
  const PhVector3f newScale(v, s.y(), s.z());
  applyProperty(_node, "scale", phWrap(newScale));
  refreshFromLocalEdit();
}
float PhPropertyModel::scaleY() const {
  return _node ? _node->transform().scale().y() : 1.0f;
}
void PhPropertyModel::setScaleY(float v) {
  if (!_node)
    return;
  auto s = _node->transform().scale();
  const PhVector3f newScale(s.x(), v, s.z());
  applyProperty(_node, "scale", phWrap(newScale));
  refreshFromLocalEdit();
}
float PhPropertyModel::scaleZ() const {
  return _node ? _node->transform().scale().z() : 1.0f;
}
void PhPropertyModel::setScaleZ(float v) {
  if (!_node)
    return;
  auto s = _node->transform().scale();
  const PhVector3f newScale(s.x(), s.y(), v);
  applyProperty(_node, "scale", phWrap(newScale));
  refreshFromLocalEdit();
}

namespace {
constexpr float kRad2Deg = 180.0f / std::numbers::pi_v<float>;
constexpr float kDeg2Rad = std::numbers::pi_v<float> / 180.0f;

float nearestEulerAngle(float angle, float reference) {
  return angle + std::round((reference - angle) / 360.0f) * 360.0f;
}

float cleanDisplayZero(float value) { return fuzzyZero(value) ? 0.0f : value; }

float eulerDistanceSquared(const std::array<float, 3> &a,
                           const std::array<float, 3> &b) {
  const float dx = a[0] - b[0];
  const float dy = a[1] - b[1];
  const float dz = a[2] - b[2];
  return dx * dx + dy * dy + dz * dz;
}
} // namespace

void PhPropertyModel::refreshRotCache() const {
  if (!_node) {
    _cachedRotX = _cachedRotY = _cachedRotZ = 0.0f;
    _rotCacheValid = false;
    return;
  }

  auto e = _node->transform().rotation().toEuler();
  std::array<float, 3> base = {
      e.x() * kRad2Deg,
      e.y() * kRad2Deg,
      e.z() * kRad2Deg,
  };

  if (_rotCacheValid) {
    const std::array<float, 3> reference = {
        _cachedRotX,
        _cachedRotY,
        _cachedRotZ,
    };

    base = {
        nearestEulerAngle(base[0], reference[0]),
        nearestEulerAngle(base[1], reference[1]),
        nearestEulerAngle(base[2], reference[2]),
    };

    std::array<float, 3> alternate = {
        nearestEulerAngle(base[0] + 180.0f, reference[0]),
        nearestEulerAngle(180.0f - base[1], reference[1]),
        nearestEulerAngle(base[2] + 180.0f, reference[2]),
    };

    if (eulerDistanceSquared(alternate, reference) <
        eulerDistanceSquared(base, reference)) {
      base = alternate;
    }
  }

  _cachedRotX = cleanDisplayZero(base[0]);
  _cachedRotY = cleanDisplayZero(base[1]);
  _cachedRotZ = cleanDisplayZero(base[2]);
  _rotCacheValid = true;
}

float PhPropertyModel::rotX() const {
  if (!_node)
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotX;
}
void PhPropertyModel::setRotX(float v) {
  if (!_node)
    return;
  if (!_rotCacheValid)
    refreshRotCache();
  _cachedRotX = v;
  const auto newRot = PhQuaternionf::fromEuler(
      _cachedRotX * kDeg2Rad, _cachedRotY * kDeg2Rad, _cachedRotZ * kDeg2Rad);
  applyProperty(_node, "rotation", phWrap(newRot));
  refreshFromLocalEdit();
}
float PhPropertyModel::rotY() const {
  if (!_node)
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotY;
}
void PhPropertyModel::setRotY(float v) {
  if (!_node)
    return;
  if (!_rotCacheValid)
    refreshRotCache();
  _cachedRotY = v;
  const auto newRot = PhQuaternionf::fromEuler(
      _cachedRotX * kDeg2Rad, _cachedRotY * kDeg2Rad, _cachedRotZ * kDeg2Rad);
  applyProperty(_node, "rotation", phWrap(newRot));
  refreshFromLocalEdit();
}
float PhPropertyModel::rotZ() const {
  if (!_node)
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotZ;
}
void PhPropertyModel::setRotZ(float v) {
  if (!_node)
    return;
  if (!_rotCacheValid)
    refreshRotCache();
  _cachedRotZ = v;
  const auto newRot = PhQuaternionf::fromEuler(
      _cachedRotX * kDeg2Rad, _cachedRotY * kDeg2Rad, _cachedRotZ * kDeg2Rad);
  applyProperty(_node, "rotation", phWrap(newRot));
  refreshFromLocalEdit();
}

namespace {
QString phVariantTypeName(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.getValueType()) {
  case VT::BOOL:
    return "bool";
  case VT::FLOAT:
    return "float";
  case VT::DOUBLE:
    return "double";
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    return "int";
  case VT::STRING:
    return "string";
  case VT::OBJECT_SHARED: {
    const auto &ti = v.getTypeInfo();
    if (ti == typeid(PhColor))
      return "PhColor";
    if (ti == typeid(PhVector2f))
      return "PhVector2f";
    if (ti == typeid(PhVector3f))
      return "PhVector3f";
    if (ti == typeid(PhVector4f))
      return "PhVector4f";
    return "object";
  }
  default:
    return "unknown";
  }
}

QVariantList phEnumValues(const PhEnumInfo *enumInfo) {
  QVariantList values;
  if (!enumInfo) {
    return values;
  }

  for (const auto &[name, value] : enumInfo->getValues()) {
    QVariantMap entry;
    entry["name"] = QString::fromStdString(name);
    entry["value"] = static_cast<qlonglong>(value);
    values.append(entry);
  }
  return values;
}

QVariant phVariantToQVariant(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.getValueType()) {
  case VT::BOOL:
    return QVariant(v.toBool());
  case VT::FLOAT:
    return QVariant(v.toFloat());
  case VT::DOUBLE:
    return QVariant(v.toDouble());
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    return QVariant(static_cast<int>(v.toInteger()));
  case VT::STRING:
    return QVariant(QString::fromStdString(v.toString()));
  case VT::OBJECT_SHARED: {
    const auto &ti = v.getTypeInfo();
    if (ti == typeid(PhColor)) {
      if (auto ptr = v.getAs<PhColor>()) {
        QVariantMap m;
        m["r"] = ptr->r;
        m["g"] = ptr->g;
        m["b"] = ptr->b;
        m["a"] = ptr->a;
        return m;
      }
    }
    if (ti == typeid(PhVector2f)) {
      if (auto ptr = v.getAs<PhVector2f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        return m;
      }
    }
    if (ti == typeid(PhVector3f)) {
      if (auto ptr = v.getAs<PhVector3f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        return m;
      }
    }
    if (ti == typeid(PhVector4f)) {
      if (auto ptr = v.getAs<PhVector4f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        m["w"] = ptr->w();
        return m;
      }
    }
    return QVariant();
  }
  default:
    return QVariant();
  }
}

QVariantMap phTransformPropMeta(const char *propName) {
  auto *ti = PhTypeRegistry::getType<PhTransformf>();
  if (!ti)
    return {{"editorVisible", true}};
  auto *prop = ti->getProperty(propName);
  if (!prop)
    return {{"editorVisible", true}};
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys())
    meta[QString::fromStdString(key)] =
        phVariantToQVariant(prop->getMetadata(key));
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

QVariantMap phPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys()) {
    meta[QString::fromStdString(key)] =
        phVariantToQVariant(prop->getMetadata(key));
  }
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

// Single reflection-driven property builder shared by every inspectable object
// (scene, resource, 2D/3D component). Produces a uniform descriptor list:
// {name, readonly, meta, typeName, value, (enum*/ref*/options)}.
QVariantList phReflectedPropertiesFor(PhObject *object, PhTypeInfo *typeInfo) {
  QVariantList props;
  if (!object || !typeInfo) {
    return props;
  }

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    auto *prop = typeInfo->getPropertyAt(i);
    auto val = prop->getValue(object);
    auto *propType = prop->getType();
    auto *enumInfo =
        propType && propType->isEnum() ? propType->getEnumInfo() : nullptr;

    QVariantMap pm;
    pm["name"] = QString::fromStdString(prop->getName());
    pm["readonly"] = prop->isReadOnly();
    pm["meta"] = phPropertyMetadata(prop);

    // Resource reference: serialized as an object id with a friendly name.
    if (prop->hasMetadata("refType")) {
      pm["typeName"] = QString("ref");
      pm["refTypeName"] =
          QString::fromStdString(prop->getMetadata("refType").toString());
      auto sharedPtr = val.getObjectRef();
      if (sharedPtr) {
        auto *obj = static_cast<PhObject *>(sharedPtr.get());
        const std::string &id = obj->getId();
        const std::string &name = obj->getName();
        pm["value"] = QString::fromStdString(id);
        pm["valueName"] = QString::fromStdString(name.empty() ? id : name);
      } else {
        pm["value"] = QString();
        pm["valueName"] = QString("None");
      }
      props.append(pm);
      continue;
    }

    // Container of references: a list of object-reference elements, each shown
    // and edited as its own reference slot.
    if (prop->hasMetadata("refElement")) {
      pm["typeName"] = QString("refList");
      pm["refTypeName"] =
          QString::fromStdString(prop->getMetadata("refElement").toString());
      QVariantList elems;
      void *cptr = val.isRawRef() ? val.getRawPtr() : val.getObjectRef().get();
      auto *subType =
          cptr ? PhTypeRegistry::getType(&val.getTypeInfo()) : nullptr;
      if (subType && subType->isContainer()) {
        auto *ci = subType->getContainerInfo();
        const size_t count = ci->getSize(cptr);
        for (size_t k = 0; k < count; ++k) {
          QVariantMap e;
          if (auto sp = ci->getAt(cptr, k).getObjectRef()) {
            auto *o = static_cast<PhObject *>(sp.get());
            const std::string &id = o->getId();
            const std::string &nm = o->getName();
            e["id"] = QString::fromStdString(id);
            e["name"] = QString::fromStdString(nm.empty() ? id : nm);
          } else {
            e["id"] = QString();
            e["name"] = QString("None");
          }
          elems.append(e);
        }
      }
      pm["value"] = elems;
      props.append(pm);
      continue;
    }

    if (enumInfo) {
      pm["typeName"] = QString("enum");
      pm["value"] = phVariantToQVariant(val);
      pm["enumName"] = QString::fromStdString(enumInfo->getName());
      pm["enumValues"] = phEnumValues(enumInfo);
      props.append(pm);
      continue;
    }

    pm["typeName"] = phVariantTypeName(val);
    pm["value"] = phVariantToQVariant(val);

    // If the property declares options_method, call it to get a dynamic
    // string list and upgrade typeName to "stringOptions"
    auto meta = pm["meta"].toMap();
    if (meta.contains("options_method") && pm["typeName"] == "string") {
      auto methodName = meta["options_method"].toString().toStdString();
      auto listResult = typeInfo->invoke(methodName, object);
      if (listResult.isString()) {
        auto parts = QString::fromStdString(listResult.toString())
                         .split('\n', Qt::SkipEmptyParts);
        QVariantList options;
        for (const auto &s : parts)
          options.append(s);
        if (!options.isEmpty()) {
          pm["typeName"] = "stringOptions";
          pm["options"] = options;
        }
      }
    }

    props.append(pm);
  }

  return props;
}

QVariantList phReflectedProperties(PhObject *object) {
  return object ? phReflectedPropertiesFor(
                      object, PhTypeRegistry::getType(&typeid(*object)))
                : QVariantList{};
}

bool phVariantFromQVariant(const PhVariant &current, const QVariant &value,
                           PhVariant &outValue) {
  using VT = PhVariant::ValueType;
  switch (current.getValueType()) {
  case VT::BOOL:
    outValue = value.toBool();
    return true;
  case VT::FLOAT:
    outValue = value.toFloat();
    return true;
  case VT::DOUBLE:
    outValue = static_cast<double>(value.toDouble());
    return true;
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    outValue = static_cast<int32_t>(value.toInt());
    return true;
  case VT::STRING:
    outValue = value.toString().toStdString();
    return true;
  case VT::OBJECT_SHARED: {
    const auto &ti = current.getTypeInfo();
    auto map = value.toMap();
    if (ti == typeid(PhColor)) {
      outValue = std::make_shared<PhColor>(
          map.value("r").toFloat(), map.value("g").toFloat(),
          map.value("b").toFloat(),
          map.contains("a") ? map.value("a").toFloat() : 1.0f);
      return true;
    }
    if (ti == typeid(PhVector2f)) {
      outValue = std::make_shared<PhVector2f>(map.value("x").toFloat(),
                                              map.value("y").toFloat());
      return true;
    }
    if (ti == typeid(PhVector3f)) {
      outValue = std::make_shared<PhVector3f>(map.value("x").toFloat(),
                                              map.value("y").toFloat(),
                                              map.value("z").toFloat());
      return true;
    }
    if (ti == typeid(PhVector4f)) {
      outValue = std::make_shared<PhVector4f>(
          map.value("x").toFloat(), map.value("y").toFloat(),
          map.value("z").toFloat(), map.value("w").toFloat());
      return true;
    }
    return false;
  }
  default:
    return false;
  }
}

PhComponent3d *getComp(PhNode3d *node, int idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return nullptr;
  return comps[idx];
}

// Resolve a property by name on `target` and convert the incoming QVariant to a
// PhVariant honoring the property's declared type (enum vs scalar/object).
// Returns the property, or nullptr if missing, read-only, or unconvertible.
PhPropertyInfo *phResolveAndConvert(PhObject *target, const std::string &name,
                                    const QVariant &value, PhVariant &out) {
  if (!target)
    return nullptr;
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*target));
  if (!typeInfo)
    return nullptr;
  auto *prop = typeInfo->getProperty(name);
  if (!prop || prop->isReadOnly())
    return nullptr;
  auto *propType = prop->getType();
  if (propType && propType->isEnum()) {
    out = static_cast<int64_t>(value.toLongLong());
    return prop;
  }
  if (!phVariantFromQVariant(prop->getValue(target), value, out))
    return nullptr;
  return prop;
}
} // namespace

QVariantList PhPropertyModel::sceneProperties() const {
  // Scene shows its base PhScene properties only (not subclass internals).
  return _scene ? phReflectedPropertiesFor(_scene,
                                           PhTypeRegistry::getType<PhScene>())
                : QVariantList{};
}

void PhPropertyModel::setSceneProperty(const QString &name,
                                       const QVariant &value) {
  if (!_scene)
    return;
  PhVariant phValue;
  auto *prop = phResolveAndConvert(_scene, name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyProperty(_scene, name.toStdString(), phValue);
  emit sceneChanged();
}

QVariantMap PhPropertyModel::positionMeta() const {
  return phTransformPropMeta("position");
}
QVariantMap PhPropertyModel::rotationMeta() const {
  return phTransformPropMeta("rotation");
}
QVariantMap PhPropertyModel::scaleMeta() const {
  return phTransformPropMeta("scale");
}

QVariantList PhPropertyModel::components() const {
  if (!_node)
    return {};
  QVariantList list;
  auto comps = _node->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    if (comp->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));

    QVariantMap m;
    m["index"] = i;
    m["enabled"] = comp->isEnabled();
    m["type"] = typeInfo ? QString::fromStdString(typeInfo->getName())
                         : QString("Unknown");
    m["properties"] = phReflectedProperties(comp);

    list.append(m);
  }
  return list;
}

QStringList PhPropertyModel::componentTypes() const {
  auto *baseType = PhTypeRegistry::getType<PhComponent3d>();
  if (!baseType)
    return {};
  QStringList result;
  for (auto *t : PhTypeRegistry::getAllDerivedTypes(baseType)) {
    if (t->getConstructorCount() > 0)
      result << QString::fromStdString(t->getName());
  }
  return result;
}

void PhPropertyModel::showAddComponentMenu() {
  auto *parentWidget = qobject_cast<QWidget *>(parent());
  QMenu menu(parentWidget);
  for (const QString &type : componentTypes())
    menu.addAction(type, this, [this, type] { addComponent(type); });
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhPropertyModel::showAddComponentMenu2d() {
  auto *parentWidget = qobject_cast<QWidget *>(parent());
  QMenu menu(parentWidget);
  for (const QString &type : componentTypes2d())
    menu.addAction(type, this, [this, type] { addComponent2d(type); });
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhPropertyModel::addComponent(const QString &typeName) {
  if (!_node)
    return;

  auto comp = phCreateComponentInstance<PhComponent3d>(typeName.toStdString());
  if (!comp)
    return;

  if (auto *scene = _node->getScene()) {
    PhRef<PhNode3d> nodeRef(_node);
    auto *commandServer = _cs;
    postSceneMutationTask(
        scene,
        [nodeRef, comp, commandServer](PhScene &) {
          auto *node = nodeRef.get();
          if (!node)
            return;
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhAddComponentCommand<PhNode3d>>(node, comp));
          else
            node->addComponent(comp);
        },
        [this] { refreshFromLocalEdit(); });
    return;
  }

  if (_cs)
    _cs->execute(
        std::make_unique<PhAddComponentCommand<PhNode3d>>(_node, comp));
  else
    _node->addComponent(comp);
  refreshFromLocalEdit();
}

void PhPropertyModel::removeComponentAt(int idx) {
  if (!_node)
    return;
  if (idx < 0)
    return;

  if (auto *scene = _node->getScene()) {
    PhRef<PhNode3d> nodeRef(_node);
    auto *commandServer = _cs;
    const auto componentIndex = static_cast<size_t>(idx);
    postSceneMutationTask(
        scene,
        [nodeRef, commandServer, componentIndex](PhScene &) {
          auto *node = nodeRef.get();
          if (!node)
            return;
          if (componentIndex >= node->getAllComponents().size())
            return;
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhRemoveComponentCommand<PhNode3d>>(
                    node, componentIndex));
          else
            node->removeComponent(node->getAllComponents()[componentIndex]);
        },
        [this] { refreshFromLocalEdit(); });
    return;
  }

  auto comps = _node->getAllComponents();
  if (idx >= static_cast<int>(comps.size()))
    return;
  if (_cs)
    _cs->execute(std::make_unique<PhRemoveComponentCommand<PhNode3d>>(
        _node, static_cast<size_t>(idx)));
  else
    _node->removeComponent(comps[idx]);
  refreshFromLocalEdit();
}

QVariantList PhPropertyModel::getRefCandidates(const QString &typeName) const {
  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return {};

  auto *targetType = PhTypeRegistry::getTypeByName(typeName.toStdString());

  QVariantList result;
  std::unordered_set<std::string> seen;

  // Resources already created in the ResourceServer
  for (const auto &id : rs->getCreatedIds()) {
    auto resource = rs->getById(id);
    if (!resource)
      continue;
    auto *resType = PhTypeRegistry::getType(&typeid(*resource));
    if (!resType)
      continue;
    if (targetType &&
        (resType == targetType || resType->isDerivedFrom(targetType))) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(resource->getId());
      const auto &name = resource->getName();
      entry["name"] =
          QString::fromStdString(name.empty() ? resource->getId() : name);
      result.append(entry);
      seen.insert(resource->getId());
    }
  }

  // Project assets of a matching type, not yet opened (loaded on assignment)
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (as && targetType) {
    for (const auto *asset : as->allAssets()) {
      if (!asset || !asset->isValid() || seen.count(asset->id))
        continue;
      auto *assetType = PhTypeRegistry::getTypeByName(asset->typeName);
      if (!assetType ||
          (assetType != targetType && !assetType->isDerivedFrom(targetType)))
        continue;
      QVariantMap entry;
      entry["id"] = QString::fromStdString(asset->id);
      entry["name"] = QString::fromStdString(
          asset->originalName.empty() ? asset->id : asset->originalName);
      result.append(entry);
      seen.insert(asset->id);
    }
  }
  return result;
}

bool PhPropertyModel::assignRefProperty(PhObject *comp, const QString &propName,
                                        const QString &objectId) {
  if (!comp)
    return false;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return false;

  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly())
    return false;

  // Empty id clears the reference.
  if (objectId.isEmpty()) {
    auto *propType = prop->getType();
    applyProperty(comp, propName.toStdString(),
                  PhVariant::fromSharedPtr(std::shared_ptr<void>(),
                                           propType ? &propType->getTypeInfo()
                                                    : nullptr));
    return true;
  }

  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return false;

  auto resource = rs->getById(objectId.toStdString());
  if (!resource) {
    // Candidate may be a project asset not yet opened — load it on demand.
    auto *as =
        _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    if (as)
      as->openAssetById(objectId.toStdString(), rs);
    resource = rs->getById(objectId.toStdString());
  }
  if (!resource)
    return false;

  auto *propType = prop->getType();
  applyProperty(comp, propName.toStdString(),
                PhVariant::fromSharedPtr(
                    std::static_pointer_cast<void>(resource),
                    propType ? &propType->getTypeInfo() : &typeid(*resource)));
  return true;
}

std::shared_ptr<PhResource>
PhPropertyModel::resolveAssetResource(const QString &assetPath) {
  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;

  // "<path>#<localId>" → a container subresource (open owner to publish it).
  const int hash = assetPath.indexOf('#');
  if (hash >= 0) {
    const QString ownerPath = assetPath.left(hash);
    const PhAsset *owner = as->getByPath(ownerPath.toStdString());
    if (!owner)
      return nullptr;
    as->openAsset(ownerPath.toStdString(), rs);
    return rs->getById(owner->id + "#" + assetPath.mid(hash + 1).toStdString());
  }

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return nullptr;
  as->openAsset(assetPath.toStdString(), rs);
  return rs->getById(asset->id);
}

// True when `resource`'s type matches the reference type named in `meta`
// (refType / refElement); permissive when the metadata is absent.
static bool resourceMatchesRefType(PhPropertyInfo *prop, const char *meta,
                                   const PhResource &resource) {
  if (!prop->hasMetadata(meta))
    return true;
  auto *target =
      PhTypeRegistry::getTypeByName(prop->getMetadata(meta).toString());
  auto *actual = PhTypeRegistry::getType(&typeid(resource));
  return target && actual &&
         (actual == target || actual->isDerivedFrom(target));
}

bool PhPropertyModel::assignRefPropertyFromAsset(PhObject *comp,
                                                 const QString &propName,
                                                 const QString &assetPath) {
  if (!comp)
    return false;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  auto *prop =
      typeInfo ? typeInfo->getProperty(propName.toStdString()) : nullptr;
  if (!prop || prop->isReadOnly())
    return false;

  auto resource = resolveAssetResource(assetPath);
  if (!resource || !resourceMatchesRefType(prop, "refType", *resource))
    return false;

  auto *propType = prop->getType();
  applyProperty(comp, propName.toStdString(),
                PhVariant::fromSharedPtr(
                    std::static_pointer_cast<void>(resource),
                    propType ? &propType->getTypeInfo() : &typeid(*resource)));
  return true;
}

bool PhPropertyModel::assignRefListElement(
    PhObject *comp, const QString &propName, int index,
    std::shared_ptr<PhResource> resource) {
  if (!comp)
    return false;
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return false;
  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly() || !prop->hasMetadata("refElement"))
    return false;

  auto *elemType =
      PhTypeRegistry::getTypeByName(prop->getMetadata("refElement").toString());
  const std::type_info *elemTi =
      elemType ? &elemType->getTypeInfo() : &typeid(PhResource);

  // Mutate the container value (a copy from the getter), then re-apply the
  // whole property through the command system for proper undo.
  PhVariant cur = prop->getValue(comp);
  void *ptr = cur.isRawRef()      ? cur.getRawPtr()
              : cur.isObjectRef() ? cur.getObjectRef().get()
                                  : nullptr;
  auto *subType = ptr ? PhTypeRegistry::getType(&cur.getTypeInfo()) : nullptr;
  if (!subType || !subType->isContainer())
    return false;
  auto *ci = subType->getContainerInfo();
  if (index < 0 || index >= static_cast<int>(ci->getSize(ptr)))
    return false;
  ci->setAt(ptr, index,
            PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                                     elemTi));
  applyProperty(comp, propName.toStdString(), cur);
  return true;
}

void PhPropertyModel::setComponentRefListElement(int componentIndex,
                                                 const QString &propName,
                                                 int index,
                                                 const QString &objectId) {
  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;
  std::shared_ptr<PhResource> resource; // empty id -> null clears the slot
  if (!objectId.isEmpty()) {
    auto *rs =
        _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
    if (!rs)
      return;
    resource = rs->getById(objectId.toStdString());
    if (!resource) {
      auto *as =
          _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
      if (as)
        as->openAssetById(objectId.toStdString(), rs);
      resource = rs->getById(objectId.toStdString());
    }
    if (!resource)
      return;
  }
  if (assignRefListElement(comp, propName, index, resource))
    refreshFromLocalEdit();
}

void PhPropertyModel::setComponentRefListElementFromAsset(
    int componentIndex, const QString &propName, int index,
    const QString &assetPath) {
  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;
  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  auto *prop =
      typeInfo ? typeInfo->getProperty(propName.toStdString()) : nullptr;
  if (!prop)
    return;

  auto resource = resolveAssetResource(assetPath);
  if (!resource || !resourceMatchesRefType(prop, "refElement", *resource))
    return;
  if (assignRefListElement(comp, propName, index, resource))
    refreshFromLocalEdit();
}

void PhPropertyModel::setRefProperty(int componentIndex,
                                     const QString &propName,
                                     const QString &objectId) {
  if (assignRefProperty(getComp(_node, componentIndex), propName, objectId))
    refreshFromLocalEdit();
}

void PhPropertyModel::setRefPropertyFromAsset(int componentIndex,
                                              const QString &propName,
                                              const QString &assetPath) {
  if (assignRefPropertyFromAsset(getComp(_node, componentIndex), propName,
                                 assetPath))
    refreshFromLocalEdit();
}

static PhComponent2d *getComp2d(PhNode2d *node, int idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return nullptr;
  return comps[idx];
}

void PhPropertyModel::setRefProperty2d(int componentIndex,
                                       const QString &propName,
                                       const QString &objectId) {
  if (assignRefProperty(getComp2d(_node2d, componentIndex), propName, objectId))
    refreshFromLocalEdit2d();
}

void PhPropertyModel::setRefPropertyFromAsset2d(int componentIndex,
                                                const QString &propName,
                                                const QString &assetPath) {
  if (assignRefPropertyFromAsset(getComp2d(_node2d, componentIndex), propName,
                                 assetPath))
    refreshFromLocalEdit2d();
}

void PhPropertyModel::setComponentProperty(int componentIndex,
                                           const QString &name,
                                           const QVariant &value) {
  if (!_node)
    return;

  if (auto *scene = _node->getScene()) {
    if (auto runtime = runtimeForScene(scene)) {
      PhRef<PhNode3d> nodeRef(_node);
      const bool threaded = runtime->isThreaded();
      const uint64_t sessionId =
          _sceneEditSessionActive && _sceneEditSessionScene == scene
              ? _sceneEditSessionId
              : 0;
      runtime->postPropertyEdit(
          sessionId,
          [nodeRef, componentIndex, propertyName = name.toStdString(),
           value](PhScene &) mutable -> std::optional<PhScenePropertyEdit> {
            auto *comp = getComp(nodeRef.get(), componentIndex);
            if (!comp)
              return std::nullopt;
            PhVariant phValue;
            auto *prop =
                phResolveAndConvert(comp, propertyName, value, phValue);
            if (!prop)
              return std::nullopt;
            return PhScenePropertyEdit{PhRef<PhObject>(comp), propertyName,
                                       std::move(phValue)};
          },
          _cs);
      if (threaded) {
        QPointer<PhPropertyModel> guard(this);
        runtime->postTask([guard](PhScene &) {
          if (guard)
            QMetaObject::invokeMethod(
                guard,
                [guard]() {
                  if (guard)
                    guard->refreshSelection();
                },
                Qt::QueuedConnection);
        });
      } else {
        runtime->tick();
        refreshFromLocalEdit();
      }
      return;
    }
  }

  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;
  PhVariant phValue;
  auto *prop = phResolveAndConvert(comp, name.toStdString(), value, phValue);
  if (!prop)
    return;

  applyProperty(comp, name.toStdString(), phValue);
  refreshFromLocalEdit();
}

// ──────────────────────────────────────────────────────────────────────────
// 2D Node support
// ──────────────────────────────────────────────────────────────────────────

void PhPropertyModel::setNode2d(PhNode2d *node) {
  if (_node2d == node && (!node || (!_node && !_resource && !_object)))
    return;
  finishEdit(false);
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode = _node != nullptr;
  const bool hadResource = _resource != nullptr;
  const bool hadScene = _scene != nullptr;
  const bool hadObject = _object != nullptr;
  _node = nullptr;
  _node2d = node;
  _resource.reset();
  _scene = nullptr;
  _object = nullptr;
  _rotCacheValid = false;
  _revision = _node2d ? _node2d->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _nodeRefreshPending = false;
  _node2dRefreshPending = false;
  _resourceRefreshPending = false;
  attachNode2dPropertyChangeConnection();
  if (hadNode)
    emit nodeChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit node2dChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey2d() const {
  return reinterpret_cast<quintptr>(_node2d);
}

QString PhPropertyModel::name2d() const {
  return _node2d ? QString::fromStdString(_node2d->getName()) : QString();
}

bool PhPropertyModel::active2d() const {
  return _node2d ? _node2d->isActive() : false;
}

QString PhPropertyModel::tag2d() const {
  return _node2d ? QString::fromStdString(_node2d->getTag()) : QString();
}

float PhPropertyModel::posX2d() const {
  return _node2d ? _node2d->position().x() : 0.0f;
}
void PhPropertyModel::setPosX2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "position",
                phWrap(PhVector2f(v, _node2d->position().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::posY2d() const {
  return _node2d ? _node2d->position().y() : 0.0f;
}
void PhPropertyModel::setPosY2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "position",
                phWrap(PhVector2f(_node2d->position().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::rot2d() const {
  return _node2d ? _node2d->rotation() : 0.0f;
}
void PhPropertyModel::setRot2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "rotation", PhVariant(v));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::scaleX2d() const {
  return _node2d ? _node2d->scale().x() : 1.0f;
}
void PhPropertyModel::setScaleX2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "scale", phWrap(PhVector2f(v, _node2d->scale().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::scaleY2d() const {
  return _node2d ? _node2d->scale().y() : 1.0f;
}
void PhPropertyModel::setScaleY2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "scale", phWrap(PhVector2f(_node2d->scale().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::sizeW() const {
  return _node2d ? _node2d->size().x() : 0.0f;
}
void PhPropertyModel::setSizeW(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "size", phWrap(PhVector2f(v, _node2d->size().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::sizeH() const {
  return _node2d ? _node2d->size().y() : 0.0f;
}
void PhPropertyModel::setSizeH(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "size", phWrap(PhVector2f(_node2d->size().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::pivotX() const {
  return _node2d ? _node2d->pivot().x() : 0.5f;
}
void PhPropertyModel::setPivotX(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "pivot", phWrap(PhVector2f(v, _node2d->pivot().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::pivotY() const {
  return _node2d ? _node2d->pivot().y() : 0.5f;
}
void PhPropertyModel::setPivotY(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "pivot", phWrap(PhVector2f(_node2d->pivot().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::opacity2d() const {
  return _node2d ? _node2d->opacity() : 1.0f;
}
void PhPropertyModel::setOpacity2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "opacity", PhVariant(v));
  refreshFromLocalEdit2d();
}

QVariantList PhPropertyModel::components2d() const {
  if (!_node2d)
    return {};
  QVariantList list;
  auto comps = _node2d->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    if (comp->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
    QVariantMap m;
    m["index"] = i;
    m["type"] = typeInfo ? QString::fromStdString(typeInfo->getName())
                         : QString("Unknown");
    m["properties"] = QVariant::fromValue(phReflectedProperties(comp));

    list.append(m);
  }
  return list;
}

QStringList PhPropertyModel::componentTypes2d() const {
  auto *baseType = PhTypeRegistry::getType<PhComponent2d>();
  if (!baseType)
    return {};
  QStringList result;
  for (auto *t : PhTypeRegistry::getAllDerivedTypes(baseType))
    if (t->getConstructorCount() > 0)
      result << QString::fromStdString(t->getName());
  return result;
}

void PhPropertyModel::addComponent2d(const QString &typeName) {
  if (!_node2d)
    return;
  auto comp = phCreateComponentInstance<PhComponent2d>(typeName.toStdString());
  if (!comp)
    return;

  if (auto *scene = _node2d->getScene()) {
    PhRef<PhNode2d> nodeRef(_node2d);
    auto *commandServer = _cs;
    postSceneMutationTask(
        scene,
        [nodeRef, comp, commandServer](PhScene &) {
          auto *node = nodeRef.get();
          if (!node)
            return;
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhAddComponentCommand<PhNode2d>>(node, comp));
          else
            node->addComponent(comp);
        },
        [this] { refreshFromLocalEdit2d(); });
    return;
  }

  if (_cs)
    _cs->execute(
        std::make_unique<PhAddComponentCommand<PhNode2d>>(_node2d, comp));
  else
    _node2d->addComponent(comp);
  refreshFromLocalEdit2d();
}

void PhPropertyModel::removeComponent2dAt(int idx) {
  if (!_node2d)
    return;
  if (idx < 0)
    return;

  if (auto *scene = _node2d->getScene()) {
    PhRef<PhNode2d> nodeRef(_node2d);
    auto *commandServer = _cs;
    const auto componentIndex = static_cast<size_t>(idx);
    postSceneMutationTask(
        scene,
        [nodeRef, commandServer, componentIndex](PhScene &) {
          auto *node = nodeRef.get();
          if (!node)
            return;
          if (componentIndex >= node->getAllComponents().size())
            return;
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhRemoveComponentCommand<PhNode2d>>(
                    node, componentIndex));
          else
            node->removeComponent(node->getAllComponents()[componentIndex]);
        },
        [this] { refreshFromLocalEdit2d(); });
    return;
  }

  auto comps = _node2d->getAllComponents();
  if (idx >= static_cast<int>(comps.size()))
    return;
  if (_cs)
    _cs->execute(std::make_unique<PhRemoveComponentCommand<PhNode2d>>(
        _node2d, static_cast<size_t>(idx)));
  else
    _node2d->removeComponent(comps[idx]);
  refreshFromLocalEdit2d();
}

void PhPropertyModel::setComponent2dProperty(int componentIndex,
                                             const QString &name,
                                             const QVariant &value) {
  if (!_node2d)
    return;

  if (auto *scene = _node2d->getScene()) {
    if (auto runtime = runtimeForScene(scene)) {
      PhRef<PhNode2d> nodeRef(_node2d);
      const bool threaded = runtime->isThreaded();
      const uint64_t sessionId =
          _sceneEditSessionActive && _sceneEditSessionScene == scene
              ? _sceneEditSessionId
              : 0;
      runtime->postPropertyEdit(
          sessionId,
          [nodeRef, componentIndex, propertyName = name.toStdString(),
           value](PhScene &) mutable -> std::optional<PhScenePropertyEdit> {
            auto *comp = getComp2d(nodeRef.get(), componentIndex);
            if (!comp)
              return std::nullopt;
            PhVariant phValue;
            auto *prop =
                phResolveAndConvert(comp, propertyName, value, phValue);
            if (!prop)
              return std::nullopt;
            return PhScenePropertyEdit{PhRef<PhObject>(comp), propertyName,
                                       std::move(phValue)};
          },
          _cs);
      if (threaded) {
        QPointer<PhPropertyModel> guard(this);
        runtime->postTask([guard](PhScene &) {
          if (guard)
            QMetaObject::invokeMethod(
                guard,
                [guard]() {
                  if (guard)
                    guard->refreshSelection();
                },
                Qt::QueuedConnection);
        });
      } else {
        runtime->tick();
        refreshFromLocalEdit2d();
      }
      return;
    }
  }

  auto comps = _node2d->getAllComponents();
  if (componentIndex < 0 || componentIndex >= static_cast<int>(comps.size()))
    return;
  auto *comp = comps[componentIndex];

  PhVariant phValue;
  auto *prop = phResolveAndConvert(comp, name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyProperty(comp, name.toStdString(), phValue);
  refreshFromLocalEdit2d();
}

static void registerQmlTypes_PhPropertyModel() {
  qmlRegisterUncreatableType<PhPropertyModel>(
      "Phantom", 1, 0, "PhPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPropertyModel)

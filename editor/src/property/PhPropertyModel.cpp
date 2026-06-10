#include "PhPropertyModel.hpp"
#include <PhAddComponentCommand.hpp>
#include <PhAssetServer.hpp>
#include <PhColor.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent2d.hpp>
#include <PhComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhFile.hpp>
#include <PhImage.hpp>
#include <PhImageTexture.hpp>
#include <PhMaterial3d.hpp>
#include <PhMath.hpp>
#include <PhMesh3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhNodePreset.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhQuaternion.hpp>
#include <PhRemoveComponentCommand.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhReflectionArchive.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhSetPropertyCommand.hpp>
#include <PhSpriteRendererComponent2d.hpp>
#include <PhTexture.hpp>
#include <PhTransform.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <unordered_set>
#include <QAction>
#include <QCoreApplication>
#include <QCursor>
#include <QFileInfo>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QVariantMap>
#include <QWidget>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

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

void phApplyProperty(PhObject *target, const std::string &name,
                     const PhVariant &value) {
  if (!target)
    return;
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, value);
  }
}

PhVariant phReadProperty(PhObject *target, const std::string &name) {
  if (!target)
    return {};
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o))
      return p->getValue(o);
  }
  return {};
}
} // namespace

PhPropertyModel::PhPropertyModel(QObject *parent) : QObject(parent) {}

PhPropertyModel::~PhPropertyModel() {
  clearNodePropertyChangeConnection();
  clearResourcePropertyChangeConnection();
}

void PhPropertyModel::beginEdit() {
  // Reference-counted so overlapping gestures (focus + wheel) coalesce into a
  // single command rather than tearing each other down.
  if (_editDepth++ == 0)
    _editCaptured = false;
  _editActive = true;
}

void PhPropertyModel::endEdit() {
  if (_editDepth == 0)
    return;
  if (--_editDepth == 0) {
    flushEdit();
    _editActive = false;
  }
}

void PhPropertyModel::flushEdit() {
  if (!_editCaptured)
    return;
  _editCaptured = false;
  auto *target = _editTarget.get();
  if (!target || !_cs)
    return;
  // No command for a gesture that ended on the same value it started with.
  if (PhReflectionArchive::valueEquals(_editOldValue, _editNewValue))
    return;
  _cs->execute(std::make_unique<PhSetPropertyCommand>(
      target, _editProperty, _editOldValue, _editNewValue));
}

void PhPropertyModel::applyProperty(PhObject *target, std::string name,
                                    PhVariant value) {
  if (!target)
    return;

  if (_editActive) {
    // Switching property/target mid-gesture flushes the previous one.
    if (_editCaptured &&
        (_editTarget.get() != target || _editProperty != name))
      flushEdit();
    if (!_editCaptured) {
      _editTarget = target;
      _editProperty = name;
      _editOldValue = phReadProperty(target, name);
      _editCaptured = true;
    }
    _editNewValue = value;
    phApplyProperty(target, name, value); // live preview, no command yet
    return;
  }

  // No active gesture: a single discrete edit. Skip unchanged values.
  if (PhReflectionArchive::valueEquals(phReadProperty(target, name), value))
    return;
  if (_cs)
    _cs->execute(std::make_unique<PhSetPropertyCommand>(target, std::move(name),
                                                        std::move(value)));
  else
    phApplyProperty(target, name, value);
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
        guard->_rotCacheValid = false;
    });
  }
}

void PhPropertyModel::setNodePointer(const QVariant &ptr) {
  setNode(static_cast<PhNode3d *>(ptr.value<void *>()));
}

void PhPropertyModel::setNode(PhNode3d *node) {
  if (_node == node && !_node2d && !_resource)
    return;
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode2d = _node2d != nullptr;
  const bool hadResource = _resource != nullptr;
  const bool hadScene = _scene != nullptr;
  _node = node;
  _node2d = nullptr;
  _resource.reset();
  _scene = nullptr;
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
  if (_resource == resource && !_node && !_node2d) {
    return;
  }

  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode = _node != nullptr;
  const bool hadNode2d = _node2d != nullptr;
  const bool hadScene = _scene != nullptr;

  _node = nullptr;
  _node2d = nullptr;
  _scene = nullptr;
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
}

void PhPropertyModel::setScene(PhScene *scene) {
  if (_scene == scene && !_node && !_node2d && !_resource && !_object) {
    emit sceneChanged();
    return;
  }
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

void PhPropertyModel::setObject(PhObject *object) {
  if (_object == object)
    return;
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

void PhPropertyModel::setObjectPointer(const QVariant &ptr) {
  setObject(reinterpret_cast<PhObject *>(ptr.value<quintptr>()));
}

QString PhPropertyModel::objectName() const {
  if (!_object)
    return {};
  return _object->getName().empty() ? objectTypeName()
                                    : QString::fromStdString(_object->getName());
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
  auto *prop =
      phResolveAndConvert(_object, name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyProperty(_object, name.toStdString(), phValue);
  emit objectChanged();
}

bool PhPropertyModel::sceneRunning() const {
  return _scene && _scene->isRunning();
}

bool PhPropertyModel::scenePaused() const {
  return _scene &&
         _scene->getSceneState() == PhScene::SceneState::Paused;
}

void PhPropertyModel::startScene() {
  if (!_scene)
    return;
  if (_scene->getSceneState() == PhScene::SceneState::Paused) {
    _scene->resume(); // Play from a paused state means resume.
  } else {
    if (!_scene->isLoaded())
      _scene->load();
    _scene->start(); // driven by the engine loop (PhSceneServer::tickAll)
  }
  emit sceneChanged();
}

void PhPropertyModel::stopScene() {
  if (!_scene)
    return;
  _scene->stop();
  emit sceneChanged();
}

void PhPropertyModel::pauseScene() {
  if (!_scene)
    return;
  if (_scene->getSceneState() == PhScene::SceneState::Running)
    _scene->pause();
  else if (_scene->getSceneState() == PhScene::SceneState::Paused)
    _scene->resume();
  emit sceneChanged();
}

void PhPropertyModel::stepScene() {
  if (_scene)
    _scene->step();
  emit sceneChanged();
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

QString PhPropertyModel::name() const {
  return _node ? QString::fromStdString(_node->getName()) : QString();
}

void PhPropertyModel::setName(const QString &name) {
  if (!_node)
    return;
  applyProperty(_node, "name", PhVariant(name.toStdString()));
  refreshFromLocalEdit();
}

bool PhPropertyModel::active() const {
  return _node ? _node->isActive() : false;
}

void PhPropertyModel::setActive(bool active) {
  if (!_node)
    return;
  applyProperty(_node, "active", PhVariant(active));
  refreshFromLocalEdit();
}

QString PhPropertyModel::tag() const {
  return _node ? QString::fromStdString(_node->getTag()) : QString();
}

void PhPropertyModel::setTag(const QString &tag) {
  if (_node) {
    applyProperty(_node, "tag", PhVariant(tag.toStdString()));
    refreshFromLocalEdit();
  }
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

    // MeshRenderer special data: mesh name + material slots
    if (auto *mr = dynamic_cast<PhMeshRendererComponent3d *>(comp)) {
      auto meshRef = mr->getMesh();
      auto mesh = meshRef.shared();
      QString meshName = "None";
      if (mesh) {
        auto meshObjName = mesh->getName();
        meshName = QString::fromStdString(meshObjName.empty() ? mesh->getId()
                                                              : meshObjName);
      }
      m["meshName"] = meshName;

      QVariantList slotList;
      if (mesh) {
        const auto &matSlots = mesh->getMaterialSlots();
        const auto &materials = mr->getMaterials();
        for (size_t si = 0; si < matSlots.size(); ++si) {
          QVariantMap s;
          s["index"] = static_cast<int>(matSlots[si].index);
          s["slotName"] = QString::fromStdString(matSlots[si].name);
          std::string matName = "None";
          if (si < materials.size() && materials[si]) {
            auto matObjName = materials[si]->getName();
            matName = matObjName.empty() ? materials[si]->getId() : matObjName;
          }
          s["materialName"] = QString::fromStdString(matName);
          slotList.append(s);
        }
      }
      m["materialSlots"] = slotList;
    }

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

  if (_cs) {
    _cs->execute(std::make_unique<PhAddComponentCommand<PhNode3d>>(_node, comp));
  } else {
    _node->addComponent(comp);
  }
  refreshFromLocalEdit();
}

void PhPropertyModel::removeComponentAt(int idx) {
  if (!_node)
    return;
  auto comps = _node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return;

  if (_cs) {
    _cs->execute(std::make_unique<PhRemoveComponentCommand<PhNode3d>>(
        _node, static_cast<size_t>(idx)));
  } else {
    _node->removeComponent(comps[idx]);
  }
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

void PhPropertyModel::setRefProperty(int componentIndex,
                                     const QString &propName,
                                     const QString &objectId) {
  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return;

  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly())
    return;

  // Empty id clears the reference.
  if (objectId.isEmpty()) {
    auto *propType = prop->getType();
    applyProperty(comp, propName.toStdString(),
                  PhVariant::fromSharedPtr(
                      std::shared_ptr<void>(),
                      propType ? &propType->getTypeInfo() : nullptr));
    refreshFromLocalEdit();
    return;
  }

  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return;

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
    return;

  auto *propType = prop->getType();
  auto variant = PhVariant::fromSharedPtr(
      std::static_pointer_cast<void>(resource),
      propType ? &propType->getTypeInfo() : &typeid(*resource));
  applyProperty(comp, propName.toStdString(), variant);
  refreshFromLocalEdit();
}

void PhPropertyModel::setRefPropertyFromAsset(int componentIndex,
                                              const QString &propName,
                                              const QString &assetPath) {
  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return;

  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly())
    return;

  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!rs || !as)
    return;

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  // Reject drops whose asset type doesn't match the declared reference type.
  if (prop->hasMetadata("refType")) {
    auto *targetType = PhTypeRegistry::getTypeByName(
        prop->getMetadata("refType").toString());
    auto *assetType = PhTypeRegistry::getTypeByName(asset->typeName);
    if (!targetType || !assetType ||
        (assetType != targetType && !assetType->isDerivedFrom(targetType)))
      return;
  }

  // Open the asset into the ResourceServer by its declared type, then assign.
  as->openAsset(assetPath.toStdString(), rs);
  auto resource = rs->getById(asset->id);
  if (!resource)
    return;

  auto *propType = prop->getType();
  auto variant = PhVariant::fromSharedPtr(
      std::static_pointer_cast<void>(resource),
      propType ? &propType->getTypeInfo() : &typeid(*resource));
  applyProperty(comp, propName.toStdString(), variant);
  refreshFromLocalEdit();
}

void PhPropertyModel::setComponentProperty(int componentIndex,
                                           const QString &name,
                                           const QVariant &value) {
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

void PhPropertyModel::setMeshFromAsset(int componentIndex,
                                       const QString &assetPath) {
  auto *comp = getComp(_node, componentIndex);
  if (!comp)
    return;

  auto *mr = dynamic_cast<PhMeshRendererComponent3d *>(comp);
  if (!mr)
    return;

  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return;

  std::shared_ptr<PhSceneContainer3d> container;
  if (_as) {
    const PhAsset *asset = _as->getByPath(assetPath.toStdString());
    if (asset) {
      container = rs->create<PhSceneContainer3d>(asset->id);
      if (container && !container->isLoaded())
        container->loadFromFile(PhAssetServer::resolveSource(*asset));
    }
  } else {
    std::string p = assetPath.toStdString();
    container = rs->create<PhSceneContainer3d>(p);
    if (container && !container->isLoaded())
      container->loadFromFile(PhFile::resolvePath(p));
  }

  if (!container || !container->isLoaded())
    return;

  PhScene3dArchive::applyContainer(*mr, *container, container->getId());
  refreshFromLocalEdit();
}

// ──────────────────────────────────────────────────────────────────────────
// 2D Node support
// ──────────────────────────────────────────────────────────────────────────

void PhPropertyModel::setNode2dPointer(const QVariant &ptr) {
  setNode2d(static_cast<PhNode2d *>(ptr.value<void *>()));
}

void PhPropertyModel::setNode2d(PhNode2d *node) {
  if (_node2d == node && !_node && !_resource)
    return;
  clearNodePropertyChangeConnection();
  clearNode2dPropertyChangeConnection();
  clearResourcePropertyChangeConnection();
  const bool hadNode = _node != nullptr;
  const bool hadResource = _resource != nullptr;
  const bool hadScene = _scene != nullptr;
  _node = nullptr;
  _node2d = node;
  _resource.reset();
  _scene = nullptr;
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
  emit node2dChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey2d() const {
  return reinterpret_cast<quintptr>(_node2d);
}

QString PhPropertyModel::name2d() const {
  return _node2d ? QString::fromStdString(_node2d->getName()) : QString();
}
void PhPropertyModel::setName2d(const QString &name) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "name", PhVariant(name.toStdString()));
  refreshFromLocalEdit2d();
}

bool PhPropertyModel::active2d() const {
  return _node2d ? _node2d->isActive() : false;
}
void PhPropertyModel::setActive2d(bool active) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "active", PhVariant(active));
  refreshFromLocalEdit2d();
}

QString PhPropertyModel::tag2d() const {
  return _node2d ? QString::fromStdString(_node2d->getTag()) : QString();
}
void PhPropertyModel::setTag2d(const QString &tag) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "tag", PhVariant(tag.toStdString()));
  refreshFromLocalEdit2d();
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
  applyProperty(_node2d, "scale",
                phWrap(PhVector2f(v, _node2d->scale().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::scaleY2d() const {
  return _node2d ? _node2d->scale().y() : 1.0f;
}
void PhPropertyModel::setScaleY2d(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "scale",
                phWrap(PhVector2f(_node2d->scale().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::sizeW() const {
  return _node2d ? _node2d->size().x() : 0.0f;
}
void PhPropertyModel::setSizeW(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "size",
                phWrap(PhVector2f(v, _node2d->size().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::sizeH() const {
  return _node2d ? _node2d->size().y() : 0.0f;
}
void PhPropertyModel::setSizeH(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "size",
                phWrap(PhVector2f(_node2d->size().x(), v)));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::pivotX() const {
  return _node2d ? _node2d->pivot().x() : 0.5f;
}
void PhPropertyModel::setPivotX(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "pivot",
                phWrap(PhVector2f(v, _node2d->pivot().y())));
  refreshFromLocalEdit2d();
}
float PhPropertyModel::pivotY() const {
  return _node2d ? _node2d->pivot().y() : 0.5f;
}
void PhPropertyModel::setPivotY(float v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "pivot",
                phWrap(PhVector2f(_node2d->pivot().x(), v)));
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
int PhPropertyModel::zOrder2d() const {
  return _node2d ? _node2d->zOrder() : 0;
}
void PhPropertyModel::setZOrder2d(int v) {
  if (!_node2d)
    return;
  applyProperty(_node2d, "zOrder", PhVariant(static_cast<int32_t>(v)));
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

    if (auto *sprite = dynamic_cast<PhSpriteRendererComponent2d *>(comp)) {
      const std::string &ap = sprite->getTextureAssetPath();
      QString texName = "None";
      if (!ap.empty()) {
        QFileInfo fi(QString::fromStdString(ap));
        texName = fi.completeBaseName();
        if (texName.isEmpty())
          texName = QString::fromStdString(ap);
      } else if (auto tex = sprite->getOwnedTextureShared()) {
        auto *ti = PhTypeRegistry::getType(&typeid(*tex));
        texName =
            ti ? QString::fromStdString(ti->getName()) : QString("(texture)");
      }
      m["textureName"] = texName;
      m["textureAssetPath"] = QString::fromStdString(ap);
    }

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
  if (_cs)
    _cs->execute(std::make_unique<PhAddComponentCommand<PhNode2d>>(_node2d, comp));
  else
    _node2d->addComponent(comp);
  refreshFromLocalEdit2d();
}

void PhPropertyModel::removeComponent2dAt(int idx) {
  if (!_node2d)
    return;
  auto comps = _node2d->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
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

void PhPropertyModel::setSpriteTexture2dFromAsset(int componentIndex,
                                                  const QString &assetPath) {
  if (!_node2d)
    return;
  auto comps = _node2d->getAllComponents();
  if (componentIndex < 0 || componentIndex >= static_cast<int>(comps.size()))
    return;
  auto *sprite =
      dynamic_cast<PhSpriteRendererComponent2d *>(comps[componentIndex]);
  if (!sprite)
    return;

  // Empty path clears the texture.
  if (assetPath.isEmpty()) {
    sprite->setOwnedTexture(nullptr);
    sprite->setTextureAssetPath("");
    refreshFromLocalEdit2d();
    return;
  }

  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!as)
    return;

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
  if (!asset)
    return;

  auto *baseTexType = PhTypeRegistry::getType<PhTexture>();
  auto *assetTypeInfo = PhTypeRegistry::getTypeByName(asset->typeName);

  // PhTexture subclass asset (e.g. PhWebCamTexture) -> shared resource.
  if (assetTypeInfo && baseTexType &&
      assetTypeInfo->isDerivedFrom(baseTexType) &&
      assetTypeInfo->getConstructorCount() > 0) {
    auto *rs =
        _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
    if (!rs || !as->openAsset(assetPath.toStdString(), rs))
      return;
    auto texture = std::dynamic_pointer_cast<PhTexture>(rs->getById(asset->id));
    if (!texture)
      return;
    sprite->setOwnedTexture(texture);
    sprite->setTextureAssetPath(assetPath.toStdString());
    refreshFromLocalEdit2d();
    return;
  }

  // Image file asset → load image into PhTexture
  std::string sourcePath = PhAssetServer::resolveSource(*asset);
  auto image = std::make_shared<PhImage>();
  if (!image->load(sourcePath.c_str()) || !image->isValid())
    return;

  auto texture = std::make_shared<PhImageTexture>();
  texture->setImage(image);
  sprite->setOwnedTexture(texture);
  sprite->setTextureAssetPath(assetPath.toStdString());
  refreshFromLocalEdit2d();
}

QVariantList PhPropertyModel::textureAssetCandidates() const {
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!as)
    return {};

  QVariantList result;
  auto append = [&](const std::string &path) {
    const PhAsset *asset = as->getByPath(path);
    if (!asset)
      return;
    QVariantMap entry;
    entry["id"] = QString::fromStdString(path); // committed back as asset path
    entry["name"] = QString::fromStdString(
        asset->originalName.empty() ? asset->id : asset->originalName);
    result.append(entry);
  };
  // Raw image assets ("texture") plus reflected PhTexture subclasses.
  for (const auto &path : as->assetPathsOfType("texture"))
    append(path);
  for (const auto &path : as->assetPathsOfType("PhTexture"))
    append(path);
  return result;
}

static void registerQmlTypes_PhPropertyModel() {
  qmlRegisterUncreatableType<PhPropertyModel>(
      "Phantom", 1, 0, "PhPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPropertyModel)

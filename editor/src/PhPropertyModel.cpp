#include "PhPropertyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhBaseClassInfo.hpp>
#include <PhColor.hpp>
#include <PhComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhQuaternion.hpp>
#include <PhResourceServer.hpp>
#include <PhSceneContainer3d.hpp>
#include <PhTransform.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QVariantMap>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <cmath>

PhPropertyModel::PhPropertyModel(QObject *parent) : QObject(parent) {}

PhPropertyModel::~PhPropertyModel() { clearNodeListener(); }

void PhPropertyModel::setAssetServer(PhAssetServer *as) { m_as = as; }
void PhPropertyModel::setResourceServer(PhResourceServer *rs) { m_rs = rs; }

void PhPropertyModel::setNodePointer(const QVariant &ptr) {
  setNode(static_cast<PhNode3d *>(ptr.value<void *>()));
}

void PhPropertyModel::setNode(PhNode3d *node) {
  if (m_node == node)
    return;
  clearNodeListener();
  m_node = node;
  m_rotCacheValid = false;
  m_revision = m_node ? m_node->getChangeRevision() : 0;
  m_pendingRevision = m_revision;
  m_refreshPending = false;
  attachNodeListener();
  emit nodeChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey() const {
  return reinterpret_cast<quintptr>(m_node);
}

void PhPropertyModel::clearNodeListener() {
  if (m_node && m_nodeListenerId != 0) {
    m_node->removeChangeListener(m_nodeListenerId);
  }
  m_nodeListenerId = 0;
}

void PhPropertyModel::attachNodeListener() {
  if (!m_node) {
    return;
  }

  QPointer<PhPropertyModel> guard(this);
  m_nodeListenerId =
      m_node->addChangeListener([guard](const PhObject::ChangeEvent &event) {
        if (!guard) {
          return;
        }

        auto *changedObject = event.object;
        const auto revision = event.revision;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject, revision]() {
              if (!guard || guard->m_node != changedObject) {
                return;
              }
              guard->scheduleNodeRefresh(revision);
            },
            Qt::QueuedConnection);
      });
}

void PhPropertyModel::refreshFromNodeChange(uint64_t revision) {
  m_refreshPending = false;
  m_pendingRevision = revision;
  if (revision <= m_revision) {
    return;
  }
  m_revision = revision;
  refreshRotCache();
  emit nodeChanged();
  emit revisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit() {
  const uint64_t objectRevision = m_node ? m_node->getChangeRevision() : 0;
  refreshFromNodeChange(std::max(m_revision + 1, objectRevision));
}

void PhPropertyModel::scheduleNodeRefresh(uint64_t revision) {
  m_pendingRevision = std::max(m_pendingRevision, revision);
  if (m_refreshPending) {
    return;
  }

  m_refreshPending = true;
  QMetaObject::invokeMethod(
      this, [this]() { refreshFromNodeChange(m_pendingRevision); },
      Qt::QueuedConnection);
}

// ============================================================================
// Name / active / tag
// ============================================================================

QString PhPropertyModel::name() const {
  return m_node ? QString::fromStdString(m_node->getName()) : QString();
}

void PhPropertyModel::setName(const QString &name) {
  if (m_node) {
    m_node->setName(name.toStdString());
    refreshFromLocalEdit();
  }
}

bool PhPropertyModel::active() const {
  return m_node ? m_node->isActive() : false;
}

void PhPropertyModel::setActive(bool active) {
  if (m_node) {
    m_node->setActive(active);
    refreshFromLocalEdit();
  }
}

QString PhPropertyModel::tag() const {
  return m_node ? QString::fromStdString(m_node->getTag()) : QString();
}

void PhPropertyModel::setTag(const QString &tag) {
  if (m_node) {
    m_node->setTag(tag.toStdString());
    refreshFromLocalEdit();
  }
}

// ============================================================================
// Position
// ============================================================================

float PhPropertyModel::posX() const {
  return m_node ? m_node->transform().position().x() : 0.0f;
}
void PhPropertyModel::setPosX(float v) {
  if (m_node) {
    auto pos = m_node->transform().position();
    m_node->transform().setPosition(PhVector3f(v, pos.y(), pos.z()));
    refreshFromLocalEdit();
  }
}
float PhPropertyModel::posY() const {
  return m_node ? m_node->transform().position().y() : 0.0f;
}
void PhPropertyModel::setPosY(float v) {
  if (m_node) {
    auto pos = m_node->transform().position();
    m_node->transform().setPosition(PhVector3f(pos.x(), v, pos.z()));
    refreshFromLocalEdit();
  }
}
float PhPropertyModel::posZ() const {
  return m_node ? m_node->transform().position().z() : 0.0f;
}
void PhPropertyModel::setPosZ(float v) {
  if (m_node) {
    auto pos = m_node->transform().position();
    m_node->transform().setPosition(PhVector3f(pos.x(), pos.y(), v));
    refreshFromLocalEdit();
  }
}

// ============================================================================
// Scale
// ============================================================================

float PhPropertyModel::scaleX() const {
  return m_node ? m_node->transform().scale().x() : 1.0f;
}
void PhPropertyModel::setScaleX(float v) {
  if (m_node) {
    auto s = m_node->transform().scale();
    m_node->transform().setScale(PhVector3f(v, s.y(), s.z()));
    refreshFromLocalEdit();
  }
}
float PhPropertyModel::scaleY() const {
  return m_node ? m_node->transform().scale().y() : 1.0f;
}
void PhPropertyModel::setScaleY(float v) {
  if (m_node) {
    auto s = m_node->transform().scale();
    m_node->transform().setScale(PhVector3f(s.x(), v, s.z()));
    refreshFromLocalEdit();
  }
}
float PhPropertyModel::scaleZ() const {
  return m_node ? m_node->transform().scale().z() : 1.0f;
}
void PhPropertyModel::setScaleZ(float v) {
  if (m_node) {
    auto s = m_node->transform().scale();
    m_node->transform().setScale(PhVector3f(s.x(), s.y(), v));
    refreshFromLocalEdit();
  }
}

// ============================================================================
// Rotation (Euler degrees, ZYX convention: X=roll, Y=pitch, Z=yaw)
// ============================================================================

static constexpr float kRad2Deg = 180.0f / M_PI;
static constexpr float kDeg2Rad = M_PI / 180.0f;

static float nearestEulerAngle(float angle, float reference) {
  return angle + std::round((reference - angle) / 360.0f) * 360.0f;
}

static float cleanDisplayZero(float value) {
  return std::abs(value) < 0.00001f ? 0.0f : value;
}

static float eulerDistanceSquared(const std::array<float, 3> &a,
                                  const std::array<float, 3> &b) {
  const float dx = a[0] - b[0];
  const float dy = a[1] - b[1];
  const float dz = a[2] - b[2];
  return dx * dx + dy * dy + dz * dz;
}

void PhPropertyModel::refreshRotCache() const {
  if (!m_node) {
    m_cachedRotX = m_cachedRotY = m_cachedRotZ = 0.0f;
    m_rotCacheValid = false;
    return;
  }

  auto e = m_node->transform().rotation().toEuler();
  std::array<float, 3> base = {
      e.x() * kRad2Deg,
      e.y() * kRad2Deg,
      e.z() * kRad2Deg,
  };

  if (m_rotCacheValid) {
    const std::array<float, 3> reference = {
        m_cachedRotX,
        m_cachedRotY,
        m_cachedRotZ,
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

  m_cachedRotX = cleanDisplayZero(base[0]);
  m_cachedRotY = cleanDisplayZero(base[1]);
  m_cachedRotZ = cleanDisplayZero(base[2]);
  m_rotCacheValid = true;
}

float PhPropertyModel::rotX() const {
  if (!m_node)
    return 0.0f;
  if (!m_rotCacheValid)
    refreshRotCache();
  return m_cachedRotX;
}
void PhPropertyModel::setRotX(float v) {
  if (!m_node)
    return;
  if (!m_rotCacheValid)
    refreshRotCache();
  m_cachedRotX = v;
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(m_cachedRotX * kDeg2Rad, m_cachedRotY * kDeg2Rad,
                               m_cachedRotZ * kDeg2Rad));
  refreshFromLocalEdit();
}
float PhPropertyModel::rotY() const {
  if (!m_node)
    return 0.0f;
  if (!m_rotCacheValid)
    refreshRotCache();
  return m_cachedRotY;
}
void PhPropertyModel::setRotY(float v) {
  if (!m_node)
    return;
  if (!m_rotCacheValid)
    refreshRotCache();
  m_cachedRotY = v;
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(m_cachedRotX * kDeg2Rad, m_cachedRotY * kDeg2Rad,
                               m_cachedRotZ * kDeg2Rad));
  refreshFromLocalEdit();
}
float PhPropertyModel::rotZ() const {
  if (!m_node)
    return 0.0f;
  if (!m_rotCacheValid)
    refreshRotCache();
  return m_cachedRotZ;
}
void PhPropertyModel::setRotZ(float v) {
  if (!m_node)
    return;
  if (!m_rotCacheValid)
    refreshRotCache();
  m_cachedRotZ = v;
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(m_cachedRotX * kDeg2Rad, m_cachedRotY * kDeg2Rad,
                               m_cachedRotZ * kDeg2Rad));
  refreshFromLocalEdit();
}

// ============================================================================
// Component list
// ============================================================================

static QString phVariantTypeName(const PhVariant &v) {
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

static QVariantList phEnumValues(const PhEnumInfo *enumInfo) {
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

static QVariant phVariantToQVariant(const PhVariant &v) {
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

static QVariantMap phTransformPropMeta(const char *propName) {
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

static QVariantMap phPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys()) {
    meta[QString::fromStdString(key)] =
        phVariantToQVariant(prop->getMetadata(key));
  }
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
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
  if (!m_node)
    return {};
  QVariantList list;
  auto comps = m_node->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));

    QVariantMap m;
    m["index"] = i;
    m["enabled"] = comp->isEnabled();
    m["type"] = typeInfo ? QString::fromStdString(typeInfo->getName())
                         : QString("Unknown");

    QVariantList props;
    if (typeInfo) {
      for (size_t j = 0; j < typeInfo->getPropertyCount(); ++j) {
        auto *prop = typeInfo->getPropertyAt(j);
        auto val = prop->getValue(comp);
        auto *propType = prop->getType();
        auto *enumInfo =
            propType && propType->isEnum() ? propType->getEnumInfo() : nullptr;
        QVariantMap pm;
        pm["name"] = QString::fromStdString(prop->getName());
        pm["readonly"] = prop->isReadOnly();
        pm["meta"] = phPropertyMetadata(prop);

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
            pm["valueName"] =
                QString::fromStdString(name.empty() ? id : name);
          } else {
            pm["value"] = QString();
            pm["valueName"] = QString("None");
          }
        } else if (enumInfo) {
          pm["typeName"] = QString("enum");
          pm["value"] = phVariantToQVariant(val);
          pm["enumName"] = QString::fromStdString(enumInfo->getName());
          pm["enumValues"] = phEnumValues(enumInfo);
        } else {
          pm["typeName"] = phVariantTypeName(val);
          pm["value"] = phVariantToQVariant(val);
        }
        props.append(pm);
      }
    }
    m["properties"] = props;
    list.append(m);
  }
  return list;
}

// ============================================================================
// Actions
// ============================================================================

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

void PhPropertyModel::addComponent(const QString &typeName) {
  if (!m_node)
    return;

  auto *typeInfo = PhTypeRegistry::getTypeByName(typeName.toStdString());
  if (!typeInfo || typeInfo->getConstructorCount() == 0)
    return;

  auto *baseType = PhTypeRegistry::getType<PhComponent3d>();
  PhBaseClassInfo *baseClassInfo = nullptr;
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    if (typeInfo->getBaseClassAt(i)->getType() == baseType) {
      baseClassInfo = typeInfo->getBaseClassAt(i);
      break;
    }
  }
  if (!baseClassInfo)
    return;

  auto variant = typeInfo->create();
  auto sharedVoid = variant.getObjectRef();
  if (!sharedVoid)
    return;

  void *basePtrRaw = baseClassInfo->cast(sharedVoid.get());
  auto comp = std::shared_ptr<PhComponent3d>(
      sharedVoid, static_cast<PhComponent3d *>(basePtrRaw));
  m_node->addComponent(comp);
  refreshFromLocalEdit();
}

void PhPropertyModel::removeComponentAt(int idx) {
  if (!m_node)
    return;
  auto comps = m_node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return;
  m_node->removeComponent(comps[idx]);
  refreshFromLocalEdit();
}

static PhComponent3d *getComp(PhNode3d *node, int idx);

QVariantList PhPropertyModel::getRefCandidates(const QString &typeName) const {
  auto *rs = m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (!rs)
    return {};

  auto *targetType =
      PhTypeRegistry::getTypeByName(typeName.toStdString());

  QVariantList result;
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
    }
  }
  return result;
}

void PhPropertyModel::setRefProperty(int componentIndex,
                                     const QString &propName,
                                     const QString &objectId) {
  auto *comp = getComp(m_node, componentIndex);
  if (!comp)
    return;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return;

  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly())
    return;

  auto *rs = m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (!rs)
    return;

  auto resource = rs->getById(objectId.toStdString());
  if (!resource)
    return;

  auto *propType = prop->getType();
  auto variant = PhVariant::fromSharedPtr(
      std::static_pointer_cast<void>(resource),
      propType ? &propType->getTypeInfo() : &typeid(*resource));
  prop->setValue(comp, variant);
  refreshFromLocalEdit();
}

void PhPropertyModel::setRefPropertyFromAsset(int componentIndex,
                                              const QString &propName,
                                              const QString &assetPath) {
  auto *comp = getComp(m_node, componentIndex);
  if (!comp)
    return;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return;

  auto *prop = typeInfo->getProperty(propName.toStdString());
  if (!prop || prop->isReadOnly())
    return;

  auto *rs = m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (!rs)
    return;

  std::shared_ptr<PhSceneContainer3d> sceneContainer;
  if (m_as) {
    const PhAsset *asset = m_as->getByPath(assetPath.toStdString());
    if (asset) {
      sceneContainer = rs->create<PhSceneContainer3d>(asset->id);
      if (sceneContainer && !sceneContainer->isLoaded())
        sceneContainer->loadFromFile(PhAssetServer::resolveSource(*asset));
    }
  } else {
    std::string p = assetPath.toStdString();
    sceneContainer = rs->create<PhSceneContainer3d>(p);
    if (sceneContainer && !sceneContainer->isLoaded())
      sceneContainer->loadFromFile(rs->resolvePath(p));
  }

  if (!sceneContainer)
    return;

  auto *propType = prop->getType();
  auto variant = PhVariant::fromSharedPtr(
      std::static_pointer_cast<void>(sceneContainer),
      propType ? &propType->getTypeInfo() : &typeid(*sceneContainer));
  prop->setValue(comp, variant);
  refreshFromLocalEdit();
}

// ============================================================================
// Component property setters
// ============================================================================

static PhComponent3d *getComp(PhNode3d *node, int idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return nullptr;
  return comps[idx];
}

void PhPropertyModel::setComponentProperty(int componentIndex,
                                           const QString &name,
                                           const QVariant &value) {
  auto *comp = getComp(m_node, componentIndex);
  if (!comp)
    return;

  auto *typeInfo = PhTypeRegistry::getType(&typeid(*comp));
  if (!typeInfo)
    return;

  auto *prop = typeInfo->getProperty(name.toStdString());
  if (!prop || prop->isReadOnly())
    return;

  auto current = prop->getValue(comp);
  PhVariant phValue;

  auto *propType = prop->getType();
  if (propType && propType->isEnum()) {
    phValue = static_cast<int64_t>(value.toLongLong());
    prop->setValue(comp, phValue);
    refreshFromLocalEdit();
    return;
  }

  using VT = PhVariant::ValueType;
  switch (current.getValueType()) {
  case VT::BOOL:
    phValue = value.toBool();
    break;
  case VT::FLOAT:
    phValue = value.toFloat();
    break;
  case VT::DOUBLE:
    phValue = static_cast<double>(value.toDouble());
    break;
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    phValue = static_cast<int32_t>(value.toInt());
    break;
  case VT::STRING:
    phValue = value.toString().toStdString();
    break;
  case VT::OBJECT_SHARED: {
    const auto &ti = current.getTypeInfo();
    auto map = value.toMap();
    if (ti == typeid(PhColor)) {
      phValue = std::make_shared<PhColor>(
          map.value("r").toFloat(), map.value("g").toFloat(),
          map.value("b").toFloat(),
          map.contains("a") ? map.value("a").toFloat() : 1.0f);
    } else if (ti == typeid(PhVector2f)) {
      phValue = std::make_shared<PhVector2f>(map.value("x").toFloat(),
                                             map.value("y").toFloat());
    } else if (ti == typeid(PhVector3f)) {
      phValue = std::make_shared<PhVector3f>(map.value("x").toFloat(),
                                             map.value("y").toFloat(),
                                             map.value("z").toFloat());
    } else if (ti == typeid(PhVector4f)) {
      phValue = std::make_shared<PhVector4f>(
          map.value("x").toFloat(), map.value("y").toFloat(),
          map.value("z").toFloat(), map.value("w").toFloat());
    }
    break;
  }
  default:
    return;
  }

  prop->setValue(comp, phValue);
  refreshFromLocalEdit();
}

static void registerQmlTypes_PhPropertyModel() {
  qmlRegisterUncreatableType<PhPropertyModel>(
      "Phantom", 1, 0, "PhPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPropertyModel)

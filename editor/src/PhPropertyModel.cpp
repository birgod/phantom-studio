#include "PhPropertyModel.hpp"
#include <PhAssetServer.hpp>
#include <PhCamera3d.hpp>
#include <PhColor.hpp>
#include <PhComponent3d.hpp>
#include <PhEngine.hpp>
#include <QCoreApplication>
#include <QQmlEngine>
#include <PhLight3d.hpp>
#include <PhMeshRenderer3d.hpp>
#include <PhModel3d.hpp>
#include <PhNode3d.hpp>
#include <PhQuaternion.hpp>
#include <PhResourceServer.hpp>
#include <PhTransform.hpp>
#include <QVariantMap>
#include <cmath>

PhPropertyModel::PhPropertyModel(QObject *parent) : QObject(parent) {}

void PhPropertyModel::setAssetServer(PhAssetServer *as) { m_as = as; }
void PhPropertyModel::setResourceServer(PhResourceServer *rs) { m_rs = rs; }

void PhPropertyModel::setNodePointer(const QVariant &ptr) {
  setNode(static_cast<PhNode3d *>(ptr.value<void *>()));
}

void PhPropertyModel::setNode(PhNode3d *node) {
  if (m_node == node && node != nullptr)
    return;
  m_node = node;
  emit nodeChanged();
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
    emit nodeChanged();
  }
}

bool PhPropertyModel::active() const {
  return m_node ? m_node->isActive() : false;
}

void PhPropertyModel::setActive(bool active) {
  if (m_node) {
    m_node->setActive(active);
    emit nodeChanged();
  }
}

QString PhPropertyModel::tag() const {
  return m_node ? QString::fromStdString(m_node->getTag()) : QString();
}

void PhPropertyModel::setTag(const QString &tag) {
  if (m_node) {
    m_node->setTag(tag.toStdString());
    emit nodeChanged();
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
    emit nodeChanged();
  }
}
float PhPropertyModel::posY() const {
  return m_node ? m_node->transform().position().y() : 0.0f;
}
void PhPropertyModel::setPosY(float v) {
  if (m_node) {
    auto pos = m_node->transform().position();
    m_node->transform().setPosition(PhVector3f(pos.x(), v, pos.z()));
    emit nodeChanged();
  }
}
float PhPropertyModel::posZ() const {
  return m_node ? m_node->transform().position().z() : 0.0f;
}
void PhPropertyModel::setPosZ(float v) {
  if (m_node) {
    auto pos = m_node->transform().position();
    m_node->transform().setPosition(PhVector3f(pos.x(), pos.y(), v));
    emit nodeChanged();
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
    emit nodeChanged();
  }
}
float PhPropertyModel::scaleY() const {
  return m_node ? m_node->transform().scale().y() : 1.0f;
}
void PhPropertyModel::setScaleY(float v) {
  if (m_node) {
    auto s = m_node->transform().scale();
    m_node->transform().setScale(PhVector3f(s.x(), v, s.z()));
    emit nodeChanged();
  }
}
float PhPropertyModel::scaleZ() const {
  return m_node ? m_node->transform().scale().z() : 1.0f;
}
void PhPropertyModel::setScaleZ(float v) {
  if (m_node) {
    auto s = m_node->transform().scale();
    m_node->transform().setScale(PhVector3f(s.x(), s.y(), v));
    emit nodeChanged();
  }
}

// ============================================================================
// Rotation (Euler degrees, ZYX convention: X=roll, Y=pitch, Z=yaw)
// ============================================================================

static constexpr float kRad2Deg = 180.0f / M_PI;
static constexpr float kDeg2Rad = M_PI / 180.0f;

float PhPropertyModel::rotX() const {
  if (!m_node) return 0.0f;
  return m_node->transform().rotation().toEuler().x() * kRad2Deg;
}
void PhPropertyModel::setRotX(float v) {
  if (!m_node) return;
  auto e = m_node->transform().rotation().toEuler();
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(v * kDeg2Rad, e.y(), e.z()));
  emit nodeChanged();
}
float PhPropertyModel::rotY() const {
  if (!m_node) return 0.0f;
  return m_node->transform().rotation().toEuler().y() * kRad2Deg;
}
void PhPropertyModel::setRotY(float v) {
  if (!m_node) return;
  auto e = m_node->transform().rotation().toEuler();
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(e.x(), v * kDeg2Rad, e.z()));
  emit nodeChanged();
}
float PhPropertyModel::rotZ() const {
  if (!m_node) return 0.0f;
  return m_node->transform().rotation().toEuler().z() * kRad2Deg;
}
void PhPropertyModel::setRotZ(float v) {
  if (!m_node) return;
  auto e = m_node->transform().rotation().toEuler();
  m_node->transform().setRotation(
      PhQuaternionf::fromEuler(e.x(), e.y(), v * kDeg2Rad));
  emit nodeChanged();
}

// ============================================================================
// Component list
// ============================================================================

QVariantList PhPropertyModel::components() const {
  if (!m_node)
    return {};
  QVariantList list;
  auto comps = m_node->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    QVariantMap m;
    m["index"] = i;
    m["enabled"] = comp->isEnabled();
    if (dynamic_cast<PhCamera3d *>(comp)) {
      auto *cam = static_cast<PhCamera3d *>(comp);
      m["type"]        = QString("PhCamera3d");
      m["fov"]         = cam->getFieldOfView();
      m["near_plane"]  = cam->getNearPlane();
      m["far_plane"]   = cam->getFarPlane();
      m["aspect_ratio"] = cam->getAspectRatio();
    } else if (dynamic_cast<PhLight3d *>(comp)) {
      auto *light = static_cast<PhLight3d *>(comp);
      m["type"] = QString("PhLight3d");
      m["intensity"] = light->getIntensity();
      auto c = light->getColor();
      m["color_r"] = c.r; m["color_g"] = c.g; m["color_b"] = c.b;
      switch (light->getLightType()) {
      case PhLight3d::LightType::Directional: m["light_type"] = QString("Directional"); break;
      case PhLight3d::LightType::Point:       m["light_type"] = QString("Point"); break;
      case PhLight3d::LightType::Spot:        m["light_type"] = QString("Spot"); break;
      }
    } else if (dynamic_cast<PhMeshRenderer3d *>(comp)) {
      auto *mr = static_cast<PhMeshRenderer3d *>(comp);
      auto model = mr->getModel();
      m["type"] = QString("PhMeshRenderer3d");
      m["model_uuid"] = model ? QString::fromStdString(model->getUuid())
                               : QString();
      m["cast_shadows"] = mr->getCastShadows();
    } else {
      m["type"] = QString("Unknown");
    }
    list.append(m);
  }
  return list;
}

// ============================================================================
// Actions
// ============================================================================

void PhPropertyModel::addCameraComponent() {
  if (!m_node)
    return;
  m_node->addComponent(std::make_shared<PhCamera3d>());
  emit nodeChanged();
}

void PhPropertyModel::addLightComponent() {
  if (!m_node)
    return;
  m_node->addComponent(std::make_shared<PhLight3d>());
  emit nodeChanged();
}

void PhPropertyModel::addMeshRendererComponent() {
  if (!m_node)
    return;
  m_node->addComponent(std::make_shared<PhMeshRenderer3d>());
  emit nodeChanged();
}

void PhPropertyModel::removeComponentAt(int idx) {
  if (!m_node)
    return;
  auto comps = m_node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return;
  m_node->removeComponent(comps[idx]);
  emit nodeChanged();
}

void PhPropertyModel::setModelPath(int componentIndex, const QString &path) {
  if (!m_node)
    return;
  auto comps = m_node->getAllComponents();
  if (componentIndex < 0 ||
      componentIndex >= static_cast<int>(comps.size()))
    return;
  auto *mr = dynamic_cast<PhMeshRenderer3d *>(comps[componentIndex]);
  if (!mr)
    return;

  auto *rs = m_rs ? m_rs : PhEngine::getInstance().getServer<PhResourceServer>();
  if (!rs)
    return;

  if (m_as) {
    const PhAsset *asset = m_as->getByPath(path.toStdString());
    if (asset) {
      auto model = rs->create<PhModel3d>(asset->uuid);
      if (model && !model->isLoaded())
        model->loadFromFile(asset->source);
      mr->setModel(model);
    }
  } else {
    std::string p = path.toStdString();
    auto model = rs->create<PhModel3d>(p);
    if (!model->isLoaded())
      model->loadFromFile(rs->resolvePath(p));
    mr->setModel(model);
  }
  emit nodeChanged();
}

// ============================================================================
// Component property setters
// ============================================================================

static PhComponent3d *getComp(PhNode3d *node, int idx) {
  if (!node) return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size())) return nullptr;
  return comps[idx];
}

void PhPropertyModel::setCameraFov(int idx, float fov) {
  auto *cam = dynamic_cast<PhCamera3d *>(getComp(m_node, idx));
  if (cam) { cam->setFieldOfView(fov); emit nodeChanged(); }
}

void PhPropertyModel::setCameraNearPlane(int idx, float v) {
  auto *cam = dynamic_cast<PhCamera3d *>(getComp(m_node, idx));
  if (cam) { cam->setNearPlane(v); emit nodeChanged(); }
}

void PhPropertyModel::setCameraFarPlane(int idx, float v) {
  auto *cam = dynamic_cast<PhCamera3d *>(getComp(m_node, idx));
  if (cam) { cam->setFarPlane(v); emit nodeChanged(); }
}

void PhPropertyModel::setLightIntensity(int idx, float v) {
  auto *light = dynamic_cast<PhLight3d *>(getComp(m_node, idx));
  if (light) { light->setIntensity(v); emit nodeChanged(); }
}

void PhPropertyModel::setLightType(int idx, const QString &type) {
  auto *light = dynamic_cast<PhLight3d *>(getComp(m_node, idx));
  if (!light) return;
  if (type == "Point")       light->setLightType(PhLight3d::LightType::Point);
  else if (type == "Spot")   light->setLightType(PhLight3d::LightType::Spot);
  else                       light->setLightType(PhLight3d::LightType::Directional);
  emit nodeChanged();
}

void PhPropertyModel::setLightColor(int idx, float r, float g, float b) {
  auto *light = dynamic_cast<PhLight3d *>(getComp(m_node, idx));
  if (light) { light->setColor(PhColor(r, g, b, 1.0f)); emit nodeChanged(); }
}

void PhPropertyModel::setMeshCastShadows(int idx, bool v) {
  auto *mr = dynamic_cast<PhMeshRenderer3d *>(getComp(m_node, idx));
  if (mr) { mr->setCastShadows(v); emit nodeChanged(); }
}

static void registerQmlTypes_PhPropertyModel() {
  qmlRegisterUncreatableType<PhPropertyModel>(
      "Phantom", 1, 0, "PhPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPropertyModel)

#include "PhAssetPropertyModel.hpp"
#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhPropertyInfo.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <QCoreApplication>
#include <QQmlEngine>
#include <set>

PhAssetPropertyModel::PhAssetPropertyModel(QObject *parent) : QObject(parent) {}

void PhAssetPropertyModel::setAssetServer(PhAssetServer *as) { m_as = as; }
void PhAssetPropertyModel::setResourceServer(PhResourceServer *rs) {
  m_rs = rs;
}

// ── PhVariant → QVariant
// ──────────────────────────────────────────────────────

static QVariant phToQ(const PhVariant &v) {
  if (v.isBool())
    return v.toBool();
  if (v.isFloat())
    return (double)v.toFloat();
  if (v.isDouble())
    return v.toDouble();
  if (v.isInteger())
    return (qlonglong)v.toInteger();
  if (v.isString())
    return QString::fromStdString(v.toString());
  return {};
}

static QString phTypeName(const PhVariant &v) {
  if (v.isBool())
    return "bool";
  if (v.isFloat())
    return "float";
  if (v.isDouble())
    return "double";
  if (v.isInteger())
    return "int";
  if (v.isString())
    return "string";
  return {};
}

static QVariantMap phAssetPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys()) {
    meta[QString::fromStdString(key)] = phToQ(prop->getMetadata(key));
  }
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

// ── Collect type + all ancestor types ────────────────────────────────────────

static void collectTypes(PhTypeInfo *type, std::vector<PhTypeInfo *> &out,
                         std::set<PhTypeInfo *> &visited) {
  if (!type || !visited.insert(type).second)
    return;
  out.push_back(type);
  for (auto *base : PhTypeRegistry::getBaseTypes(type))
    collectTypes(base, out, visited);
}

// ── QVariant → PhVariant with exact type matching ────────────────────────────
// The setter lambda uses getValue<T>() which requires the exact variant type.

static PhVariant qToPhExact(const QVariant &qv, const PhVariant &current) {
  using VT = PhVariant::ValueType;
  switch (current.getValueType()) {
  case VT::BOOL:
    return PhVariant(qv.toBool());
  case VT::INT8:
    return PhVariant((int8_t)qv.toInt());
  case VT::INT16:
    return PhVariant((int16_t)qv.toInt());
  case VT::INT32:
    return PhVariant((int32_t)qv.toInt());
  case VT::INT64:
    return PhVariant((int64_t)qv.toLongLong());
  case VT::UINT8:
    return PhVariant((uint8_t)qv.toUInt());
  case VT::UINT16:
    return PhVariant((uint16_t)qv.toUInt());
  case VT::UINT32:
    return PhVariant((uint32_t)qv.toUInt());
  case VT::UINT64:
    return PhVariant((uint64_t)qv.toULongLong());
  case VT::FLOAT:
    return PhVariant((float)qv.toDouble());
  case VT::DOUBLE:
    return PhVariant(qv.toDouble());
  case VT::STRING:
    return PhVariant(qv.toString().toStdString());
  default:
    return {};
  }
}

// ── Try to create resource via reflection for types not handled by openAsset ─

static std::shared_ptr<PhResource>
createResourceByTypeName(const std::string &typeName) {
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhResource");
  if (!ti || !base)
    return nullptr;
  if (!PhTypeRegistry::isDerivedFrom(ti, base))
    return nullptr;
  if (ti->isAbstract() || ti->getConstructorCount() == 0)
    return nullptr;

  PhVariant created = ti->create();
  auto voidPtr = created.getObjectRef();
  if (!voidPtr)
    return nullptr;

  // Single inheritance guarantees same pointer address for all bases.
  return std::static_pointer_cast<PhResource>(voidPtr);
}

// ── Resolve the live resource object ─────────────────────────────────────────

std::shared_ptr<PhResource> PhAssetPropertyModel::resolveResource() const {
  if (!m_hasAsset)
    return nullptr;

  // Prefer ResourceServer (authoritative, may have loaded data)
  if (m_rs && !m_assetId.isEmpty()) {
    auto rs = m_rs->getById(m_assetId.toStdString());
    if (rs)
      return rs;
  }

  // Fall back to locally created resource
  return m_localResource;
}

// ── Public API
// ────────────────────────────────────────────────────────────────

void PhAssetPropertyModel::loadAsset(const QString &path) {
  m_localResource.reset();

  if (path.isEmpty()) {
    m_hasAsset = false;
    m_assetPath.clear();
    m_assetName.clear();
    m_assetType.clear();
    m_assetMode.clear();
    m_assetSource.clear();
    m_assetId.clear();
    emit assetChanged();
    return;
  }

  const PhAsset *asset = m_as ? m_as->getByPath(path.toStdString()) : nullptr;
  if (!asset) {
    m_hasAsset = false;
    emit assetChanged();
    return;
  }

  m_hasAsset = true;
  m_assetPath = path;
  m_assetName = QString::fromStdString(asset->originalName);
  m_assetType = QString::fromStdString(asset->typeName);
  m_assetMode = QString::fromStdString(asset->mode);
  m_assetSource = QString::fromStdString(asset->source);
  m_assetId = QString::fromStdString(asset->id);

  // Try to load into ResourceServer (handles model/texture/scene)
  if (m_as && m_rs && !m_rs->isCreated(m_assetId.toStdString()))
    m_as->openAsset(path.toStdString(), m_rs);

  // If still not in ResourceServer (e.g. material/shader created as asset),
  // create a local instance via reflection so we can inspect/edit properties.
  if (m_rs && !m_rs->getById(m_assetId.toStdString()))
    m_localResource = createResourceByTypeName(m_assetType.toStdString());

  emit assetChanged();
}

void PhAssetPropertyModel::setAssetSource(const QString &source) {
  if (!m_hasAsset || m_assetPath.isEmpty() || source == m_assetSource)
    return;

  PhAsset a = PhAsset::load(m_assetPath.toStdString());
  if (!a.isValid())
    return;

  a.source = PhAssetServer::makeAssetSourcePath(source.toStdString());
  if (a.save(m_assetPath.toStdString())) {
    m_assetSource = QString::fromStdString(a.source);
    if (m_as)
      m_as->loadAsset(m_assetPath.toStdString());
    emit assetChanged();
  }
}

QVariantList PhAssetPropertyModel::resourceProperties() const {
  auto resource = resolveResource();
  if (!resource)
    return {};

  PhTypeInfo *typeInfo = PhTypeRegistry::getType(&typeid(*resource));
  if (!typeInfo)
    return {};

  std::vector<PhTypeInfo *> types;
  std::set<PhTypeInfo *> visited;
  collectTypes(typeInfo, types, visited);

  QVariantList result;
  std::set<std::string> seen;

  for (auto *ti : types) {
    for (size_t i = 0; i < ti->getPropertyCount(); ++i) {
      PhPropertyInfo *prop = ti->getPropertyAt(i);
      const std::string &name = prop->getName();
      if (!seen.insert(name).second)
        continue;

      PhVariant val = prop->getValue(resource.get());
      QString tn = phTypeName(val);
      if (tn.isEmpty())
        continue;

      QVariantMap entry;
      entry["name"] = QString::fromStdString(name);
      entry["typeName"] = tn;
      entry["value"] = phToQ(val);
      entry["readonly"] = prop->isReadOnly();
      entry["meta"] = phAssetPropertyMetadata(prop);
      result.append(entry);
    }
  }
  return result;
}

void PhAssetPropertyModel::setResourceProperty(const QString &name,
                                               const QVariant &value) {
  auto resource = resolveResource();
  if (!resource)
    return;

  PhTypeInfo *typeInfo = PhTypeRegistry::getType(&typeid(*resource));
  if (!typeInfo)
    return;

  std::vector<PhTypeInfo *> types;
  std::set<PhTypeInfo *> visited;
  collectTypes(typeInfo, types, visited);

  const std::string stdName = name.toStdString();
  for (auto *ti : types) {
    PhPropertyInfo *prop = ti->getProperty(stdName);
    if (!prop || prop->isReadOnly())
      continue;

    PhVariant current = prop->getValue(resource.get());
    PhVariant newVal = qToPhExact(value, current);
    if (!newVal.isValid())
      return;

    prop->setValue(resource.get(), newVal);
    emit assetChanged();
    return;
  }
}

static void registerQmlTypes_PhAssetPropertyModel() {
  qmlRegisterUncreatableType<PhAssetPropertyModel>(
      "Phantom", 1, 0, "PhAssetPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhAssetPropertyModel)

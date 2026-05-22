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

void PhAssetPropertyModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhAssetPropertyModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }

namespace {

QVariant phToQ(const PhVariant &v) {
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

QString phTypeName(const PhVariant &v) {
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

QVariantMap phAssetPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys()) {
    meta[QString::fromStdString(key)] = phToQ(prop->getMetadata(key));
  }
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

void collectTypes(PhTypeInfo *type, std::vector<PhTypeInfo *> &out,
                  std::set<PhTypeInfo *> &visited) {
  if (!type || !visited.insert(type).second)
    return;
  out.push_back(type);
  for (auto *base : PhTypeRegistry::getBaseTypes(type))
    collectTypes(base, out, visited);
}

// The setter requires the exact variant type to match getValue<T>().
PhVariant qToPhExact(const QVariant &qv, const PhVariant &current) {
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

std::shared_ptr<PhResource>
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

} // namespace

std::shared_ptr<PhResource> PhAssetPropertyModel::resolveResource() const {
  if (!_hasAsset)
    return nullptr;

  if (_rs && !_assetId.isEmpty()) {
    auto rs = _rs->getById(_assetId.toStdString());
    if (rs)
      return rs;
  }

  return _localResource;
}

void PhAssetPropertyModel::loadAsset(const QString &path) {
  _localResource.reset();

  if (path.isEmpty()) {
    _hasAsset = false;
    _assetPath.clear();
    _assetName.clear();
    _assetType.clear();
    _assetMode.clear();
    _assetSource.clear();
    _assetId.clear();
    emit assetChanged();
    return;
  }

  const PhAsset *asset = _as ? _as->getByPath(path.toStdString()) : nullptr;
  if (!asset) {
    _hasAsset = false;
    emit assetChanged();
    return;
  }

  _hasAsset = true;
  _assetPath = path;
  _assetName = QString::fromStdString(asset->originalName);
  _assetType = QString::fromStdString(asset->typeName);
  _assetMode = QString::fromStdString(asset->mode);
  _assetSource = QString::fromStdString(asset->source);
  _assetId = QString::fromStdString(asset->id);

  // Try to load into ResourceServer (handles model/texture/scene)
  if (_as && _rs && !_rs->isCreated(_assetId.toStdString()))
    _as->openAsset(path.toStdString(), _rs);

  // If still not in ResourceServer (e.g. material/shader created as asset),
  // create a local instance via reflection so we can inspect/edit properties.
  if (_rs && !_rs->getById(_assetId.toStdString()))
    _localResource = createResourceByTypeName(_assetType.toStdString());

  emit assetChanged();
}

void PhAssetPropertyModel::setAssetSource(const QString &source) {
  if (!_hasAsset || _assetPath.isEmpty() || source == _assetSource)
    return;

  PhAsset a = PhAsset::load(_assetPath.toStdString());
  if (!a.isValid())
    return;

  a.source = PhAssetServer::makeAssetSourcePath(source.toStdString());
  if (a.save(_assetPath.toStdString())) {
    _assetSource = QString::fromStdString(a.source);
    if (_as)
      _as->loadAsset(_assetPath.toStdString());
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

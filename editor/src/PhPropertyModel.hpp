#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>
#include <memory>

class PhNode3d;
class PhAssetServer;
class PhResourceServer;
class PhCommandServer;

class PhPropertyModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(QString name READ name WRITE setName NOTIFY nodeChanged)
  Q_PROPERTY(bool active READ active WRITE setActive NOTIFY nodeChanged)
  Q_PROPERTY(QString tag READ tag WRITE setTag NOTIFY nodeChanged)
  Q_PROPERTY(quintptr nodeKey READ nodeKey NOTIFY nodeChanged)
  Q_PROPERTY(qulonglong revision READ revision NOTIFY revisionChanged)

  Q_PROPERTY(float posX READ posX WRITE setPosX NOTIFY nodeChanged)
  Q_PROPERTY(float posY READ posY WRITE setPosY NOTIFY nodeChanged)
  Q_PROPERTY(float posZ READ posZ WRITE setPosZ NOTIFY nodeChanged)

  Q_PROPERTY(float scaleX READ scaleX WRITE setScaleX NOTIFY nodeChanged)
  Q_PROPERTY(float scaleY READ scaleY WRITE setScaleY NOTIFY nodeChanged)
  Q_PROPERTY(float scaleZ READ scaleZ WRITE setScaleZ NOTIFY nodeChanged)

  Q_PROPERTY(float rotX READ rotX WRITE setRotX NOTIFY nodeChanged)
  Q_PROPERTY(float rotY READ rotY WRITE setRotY NOTIFY nodeChanged)
  Q_PROPERTY(float rotZ READ rotZ WRITE setRotZ NOTIFY nodeChanged)

  Q_PROPERTY(QVariantList components READ components NOTIFY nodeChanged)
  Q_PROPERTY(QStringList componentTypes READ componentTypes CONSTANT)

  Q_PROPERTY(QVariantMap positionMeta READ positionMeta CONSTANT)
  Q_PROPERTY(QVariantMap rotationMeta READ rotationMeta CONSTANT)
  Q_PROPERTY(QVariantMap scaleMeta READ scaleMeta CONSTANT)

  Q_PROPERTY(bool hasNode READ hasNode NOTIFY nodeChanged)

public:
  explicit PhPropertyModel(QObject *parent = nullptr);
  ~PhPropertyModel() override;

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);
  void setCommandServer(PhCommandServer *cs);

  void setNode(PhNode3d *node);
  PhNode3d *node() const { return _node; }
  quintptr nodeKey() const;
  qulonglong revision() const { return _revision; }
  bool hasNode() const { return _node != nullptr; }

  QString name() const;
  void setName(const QString &name);
  bool active() const;
  void setActive(bool active);
  QString tag() const;
  void setTag(const QString &tag);

  float posX() const;
  void setPosX(float v);
  float posY() const;
  void setPosY(float v);
  float posZ() const;
  void setPosZ(float v);

  float scaleX() const;
  void setScaleX(float v);
  float scaleY() const;
  void setScaleY(float v);
  float scaleZ() const;
  void setScaleZ(float v);

  float rotX() const;
  void setRotX(float v);
  float rotY() const;
  void setRotY(float v);
  float rotZ() const;
  void setRotZ(float v);

  QVariantMap positionMeta() const;
  QVariantMap rotationMeta() const;
  QVariantMap scaleMeta() const;

  QVariantList components() const;
  QStringList componentTypes() const;

  Q_INVOKABLE void setNodePointer(const QVariant &ptr);

  Q_INVOKABLE void addComponent(const QString &typeName);
  Q_INVOKABLE void removeComponentAt(int index);

  Q_INVOKABLE QVariantList getRefCandidates(const QString &typeName) const;
  Q_INVOKABLE void setRefProperty(int componentIndex, const QString &propName,
                                  const QString &objectId);
  Q_INVOKABLE void setRefPropertyFromAsset(int componentIndex,
                                           const QString &propName,
                                           const QString &assetPath);
  Q_INVOKABLE void setComponentProperty(int componentIndex, const QString &name,
                                        const QVariant &value);

  Q_INVOKABLE void setMeshFromAsset(int componentIndex,
                                    const QString &assetPath);

signals:
  void nodeChanged();
  void revisionChanged();

private:
  void clearNodeListener();
  void attachNodeListener();
  void refreshFromNodeChange(uint64_t revision);
  void refreshFromLocalEdit();
  void scheduleNodeRefresh(uint64_t revision);
  void refreshRotCache() const;

  PhNode3d *_node = nullptr;
  uint64_t _nodeListenerId = 0;
  uint64_t _revision = 0;
  uint64_t _pendingRevision = 0;
  bool _refreshPending = false;
  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  PhCommandServer *_cs = nullptr;
  size_t _historyCallbackId = 0;

  // Cached Euler angles to prevent quaternion round-trip drift on repeated
  // edits
  mutable float _cachedRotX = 0.0f;
  mutable float _cachedRotY = 0.0f;
  mutable float _cachedRotZ = 0.0f;
  mutable bool _rotCacheValid = false;
};

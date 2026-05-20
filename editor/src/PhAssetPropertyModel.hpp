#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>

class PhAssetServer;
class PhResourceServer;
class PhResource;

class PhAssetPropertyModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasAsset READ hasAsset NOTIFY assetChanged)
  Q_PROPERTY(QString assetPath READ assetPath NOTIFY assetChanged)
  Q_PROPERTY(QString assetName READ assetName NOTIFY assetChanged)
  Q_PROPERTY(QString assetType READ assetType NOTIFY assetChanged)
  Q_PROPERTY(QString assetMode READ assetMode NOTIFY assetChanged)
  Q_PROPERTY(QString assetSource READ assetSource WRITE setAssetSource NOTIFY
                 assetChanged)
  Q_PROPERTY(QString assetUuid READ assetUuid NOTIFY assetChanged)
  Q_PROPERTY(QVariantList resourceProperties READ resourceProperties NOTIFY
                 assetChanged)

public:
  explicit PhAssetPropertyModel(QObject *parent = nullptr);

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);

  bool hasAsset() const { return m_hasAsset; }
  QString assetPath() const { return m_assetPath; }
  QString assetName() const { return m_assetName; }
  QString assetType() const { return m_assetType; }
  QString assetMode() const { return m_assetMode; }
  QString assetSource() const { return m_assetSource; }
  QString assetUuid() const { return m_assetUuid; }
  QVariantList resourceProperties() const;

  Q_INVOKABLE void loadAsset(const QString &path);
  void setAssetSource(const QString &source);
  Q_INVOKABLE void setResourceProperty(const QString &name,
                                       const QVariant &value);

signals:
  void assetChanged();

private:
  std::shared_ptr<PhResource> resolveResource() const;

  PhAssetServer *m_as = nullptr;
  PhResourceServer *m_rs = nullptr;
  bool m_hasAsset = false;
  QString m_assetPath;
  QString m_assetName;
  QString m_assetType;
  QString m_assetMode;
  QString m_assetSource;
  QString m_assetUuid;

  // Holds a locally-created resource for asset types not loaded via openAsset
  // (e.g. materials created with createAsset whose source is the .asset file
  // itself)
  mutable std::shared_ptr<PhResource> m_localResource;
};

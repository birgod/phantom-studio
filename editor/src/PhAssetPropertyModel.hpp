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
  Q_PROPERTY(QString assetId READ assetId NOTIFY assetChanged)
  Q_PROPERTY(QVariantList resourceProperties READ resourceProperties NOTIFY
                 assetChanged)

public:
  explicit PhAssetPropertyModel(QObject *parent = nullptr);

  void setAssetServer(PhAssetServer *as);
  void setResourceServer(PhResourceServer *rs);

  bool hasAsset() const { return _hasAsset; }
  QString assetPath() const { return _assetPath; }
  QString assetName() const { return _assetName; }
  QString assetType() const { return _assetType; }
  QString assetMode() const { return _assetMode; }
  QString assetSource() const { return _assetSource; }
  QString assetId() const { return _assetId; }
  QVariantList resourceProperties() const;

  Q_INVOKABLE void loadAsset(const QString &path);
  void setAssetSource(const QString &source);
  Q_INVOKABLE void setResourceProperty(const QString &name,
                                       const QVariant &value);

signals:
  void assetChanged();

private:
  std::shared_ptr<PhResource> resolveResource() const;

  PhAssetServer *_as = nullptr;
  PhResourceServer *_rs = nullptr;
  bool _hasAsset = false;
  QString _assetPath;
  QString _assetName;
  QString _assetType;
  QString _assetMode;
  QString _assetSource;
  QString _assetId;

  // Holds a locally-created resource for asset types not loaded via openAsset
  // (e.g. materials created with createAsset whose source is the .asset file
  // itself)
  mutable std::shared_ptr<PhResource> _localResource;
};

#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QStringList>

class PhResourceServer;

class PhResourceBrowserModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QString rootPath READ rootPath WRITE setRootPath NOTIFY
                 rootPathChanged)
  Q_PROPERTY(QString currentPath READ currentPath WRITE setCurrentPath NOTIFY
                 currentPathChanged)

public:
  enum Roles {
    NameRole = Qt::UserRole + 1,
    PathRole,
    IsDirectoryRole,
    IsLoadedRole,
    TypeRole,
  };

  explicit PhResourceBrowserModel(QObject *parent = nullptr);

  void setResourceServer(PhResourceServer *rs);

  QString rootPath() const;
  void setRootPath(const QString &path);

  QString currentPath() const;
  void setCurrentPath(const QString &path);

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void navigateUp();
  Q_INVOKABLE void navigateInto(int row);
  Q_INVOKABLE void refresh();

signals:
  void rootPathChanged();
  void currentPathChanged();

private:
  struct Entry {
    QString name;
    QString path;
    bool isDirectory = false;
    bool isLoaded = false;
    QString type;
  };

  void rebuildEntries();
  static QString resourceType(const QString &name);

  PhResourceServer *m_rs = nullptr;
  QString m_rootPath;
  QString m_currentPath;
  QList<Entry> m_entries;
};

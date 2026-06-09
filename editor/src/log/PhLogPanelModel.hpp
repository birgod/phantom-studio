#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QList>
#include <QObject>
#include <QString>

struct PhLogEntry {
  int level;
  QString time;
  QString message;
};

class PhLogPanelModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
  enum Roles { LevelRole = Qt::UserRole + 1, TimeRole, MessageRole, ColorRole };

  explicit PhLogPanelModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  Q_INVOKABLE void clear();

public slots:
  void appendEntry(int level, const QString &time, const QString &message);

signals:
  void countChanged();

private:
  static QColor colorForLevel(int level);

  QList<PhLogEntry> _entries;
};

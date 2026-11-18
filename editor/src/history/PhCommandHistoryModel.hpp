#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QStringList>

class PhCommandServer;

class PhCommandHistoryModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
  Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
  Q_PROPERTY(int cursorPosition READ cursorPosition NOTIFY historyChanged)

public:
  enum Roles { NameRole = Qt::UserRole + 1, IsAppliedRole };

  explicit PhCommandHistoryModel(QObject *parent = nullptr);

  void setCommandServer(PhCommandServer *cs);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  bool canUndo() const;
  bool canRedo() const;
  int cursorPosition() const;

  Q_INVOKABLE void undo();
  Q_INVOKABLE void redo();
  Q_INVOKABLE void navigateTo(int index);

signals:
  void historyChanged();

private:
  void refresh();

  PhCommandServer *_cs = nullptr;
  uint64_t _callbackId = 0;
  QStringList _names;
  int _cursor = 0;
};

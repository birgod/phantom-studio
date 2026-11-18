#include "history/PhCommandHistoryModel.hpp"

#include <command/PhCommandServer.hpp>

#include <QMetaObject>
#include <QPointer>

PhCommandHistoryModel::PhCommandHistoryModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhCommandHistoryModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _callbackId)
    _cs->historyChanged().disconnect(_callbackId);

  _cs = cs;
  _callbackId = 0;

  if (_cs) {
    QPointer<PhCommandHistoryModel> guard(this);
    _callbackId =
        _cs->historyChanged().connect([guard](const PhHistoryChangedEvent &) {
          if (guard)
            QMetaObject::invokeMethod(guard, &PhCommandHistoryModel::refresh,
                                      Qt::QueuedConnection);
        });
  }
  refresh();
}

int PhCommandHistoryModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid())
    return 0;
  return _names.size();
}

QVariant PhCommandHistoryModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= _names.size())
    return {};

  switch (role) {
  case NameRole:
    return _names.at(index.row());
  case IsAppliedRole:
    return index.row() < _cursor;
  default:
    return {};
  }
}

QHash<int, QByteArray> PhCommandHistoryModel::roleNames() const {
  return {{NameRole, "name"}, {IsAppliedRole, "isApplied"}};
}

bool PhCommandHistoryModel::canUndo() const { return _cs && _cs->canUndo(); }

bool PhCommandHistoryModel::canRedo() const { return _cs && _cs->canRedo(); }

int PhCommandHistoryModel::cursorPosition() const { return _cursor; }

void PhCommandHistoryModel::undo() {
  if (_cs)
    _cs->undo();
}

void PhCommandHistoryModel::redo() {
  if (_cs)
    _cs->redo();
}

void PhCommandHistoryModel::navigateTo(int index) {
  if (!_cs)
    return;

  const int target = index + 1; // cursor past last applied entry
  while (static_cast<int>(_cs->getCursorPosition()) > target && _cs->canUndo())
    _cs->undo();
  while (static_cast<int>(_cs->getCursorPosition()) < target && _cs->canRedo())
    _cs->redo();
}

void PhCommandHistoryModel::refresh() {
  beginResetModel();
  if (_cs) {
    const auto names = _cs->getHistoryNames();
    _names.clear();
    _names.reserve(static_cast<qsizetype>(names.size()));
    for (const auto &n : names)
      _names.append(QString::fromStdString(n));
    _cursor = static_cast<int>(_cs->getCursorPosition());
  } else {
    _names.clear();
    _cursor = 0;
  }
  endResetModel();
  emit historyChanged();
}

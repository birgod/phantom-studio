#include "PhLogPanelModel.hpp"
#include <spdlog/spdlog.h>

PhLogPanelModel::PhLogPanelModel(QObject *parent)
    : QAbstractListModel(parent) {}

int PhLogPanelModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid())
    return 0;
  return static_cast<int>(_entries.size());
}

QVariant PhLogPanelModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() >= _entries.size())
    return {};

  const auto &e = _entries[index.row()];
  switch (role) {
  case LevelRole:   return e.level;
  case TimeRole:    return e.time;
  case MessageRole: return e.message;
  case ColorRole:   return colorForLevel(e.level).name();
  }
  return {};
}

QHash<int, QByteArray> PhLogPanelModel::roleNames() const {
  return {
      {LevelRole,   "level"},
      {TimeRole,    "time"},
      {MessageRole, "message"},
      {ColorRole,   "levelColor"},
  };
}

void PhLogPanelModel::appendEntry(int level, const QString &time,
                                  const QString &message) {
  beginInsertRows({}, _entries.size(), _entries.size());
  _entries.append({level, time, message});
  endInsertRows();
  emit countChanged();
}

void PhLogPanelModel::clear() {
  beginResetModel();
  _entries.clear();
  endResetModel();
  emit countChanged();
}

QColor PhLogPanelModel::colorForLevel(int level) {
  switch (level) {
  case SPDLOG_LEVEL_TRACE:    return QColor("#888888");
  case SPDLOG_LEVEL_DEBUG:    return QColor("#9cdcfe");
  case SPDLOG_LEVEL_INFO:     return QColor("#cccccc");
  case SPDLOG_LEVEL_WARN:     return QColor("#dcdcaa");
  case SPDLOG_LEVEL_ERROR:    return QColor("#f44747");
  case SPDLOG_LEVEL_CRITICAL: return QColor("#ff0000");
  default:                    return QColor("#cccccc");
  }
}

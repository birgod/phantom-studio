#include "PhLogPanelModel.hpp"
#include "PhEditor.hpp"
#include "theme/PhTheme.hpp"
#include <spdlog/spdlog.h>

PhLogPanelModel::PhLogPanelModel(QObject *parent) : QAbstractListModel(parent) {
  // Severity tints come from the theme, and the view caches them per row, so
  // re-emit them when the theme changes.
  if (auto *theme = PhEditor::getInstance().theme())
    connect(theme, &PhTheme::changed, this, [this] {
      if (!_entries.isEmpty())
        emit dataChanged(index(0), index(_entries.size() - 1), {ColorRole});
    });
}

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
  case LevelRole:
    return e.level;
  case TimeRole:
    return e.time;
  case MessageRole:
    return e.message;
  case ColorRole:
    return colorForLevel(e.level).name();
  }
  return {};
}

QHash<int, QByteArray> PhLogPanelModel::roleNames() const {
  return {
      {LevelRole, "level"},
      {TimeRole, "time"},
      {MessageRole, "message"},
      {ColorRole, "levelColor"},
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
  const char *token = "log.info";
  switch (level) {
  case SPDLOG_LEVEL_TRACE:
    token = "log.trace";
    break;
  case SPDLOG_LEVEL_DEBUG:
    token = "log.debug";
    break;
  case SPDLOG_LEVEL_WARN:
    token = "log.warn";
    break;
  case SPDLOG_LEVEL_ERROR:
    token = "log.error";
    break;
  case SPDLOG_LEVEL_CRITICAL:
    token = "log.critical";
    break;
  default:
    break;
  }
  auto *theme = PhEditor::getInstance().theme();
  return theme ? theme->color(QString::fromLatin1(token), QColor("#cccccc"))
               : QColor("#cccccc");
}

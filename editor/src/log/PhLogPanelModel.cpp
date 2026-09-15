#include "PhLogPanelModel.hpp"
#include "PhEditor.hpp"
#include "theme/PhTheme.hpp"
#include <QClipboard>
#include <QCursor>
#include <QGuiApplication>
#include <QMenu>
#include <QWidget>
#include <spdlog/spdlog.h>

PhLogPanelModel::PhLogPanelModel(QObject *parent) : QAbstractListModel(parent) {
  // Severity tints come from the theme, and the view caches them per row, so
  // re-emit them when the theme changes.
  if (auto *theme = PhEditor::getInstance().theme())
    connect(theme, &PhTheme::changed, this, [this] {
      if (!_rows.isEmpty())
        emit dataChanged(index(0), index(_rows.size() - 1), {ColorRole});
    });
}

int PhLogPanelModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid())
    return 0;
  return static_cast<int>(_rows.size());
}

QVariant PhLogPanelModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() >= _rows.size())
    return {};

  const Row &row = _rows[index.row()];
  const auto &e = _entries[row.first];
  switch (role) {
  case LevelRole:
    return e.level;
  case TimeRole:
    return _entries[row.last].time;
  case MessageRole:
    return e.message;
  case ColorRole:
    return colorForLevel(e.level).name();
  case RepeatRole:
    return row.repeat;
  case SelectedRole:
    return _selected.contains(row.first);
  }
  return {};
}

QHash<int, QByteArray> PhLogPanelModel::roleNames() const {
  return {
      {LevelRole, "level"},     {TimeRole, "time"},
      {MessageRole, "message"}, {ColorRole, "levelColor"},
      {RepeatRole, "repeat"},   {SelectedRole, "selected"},
  };
}

void PhLogPanelModel::appendEntry(int level, const QString &time,
                                  const QString &message) {
  _entries.append({level, time, message});
  ++_counts[bucketOf(level)];
  emit levelCountsChanged();

  if (accepts(_entries.back()))
    addRow(static_cast<int>(_entries.size()) - 1, true);
}

void PhLogPanelModel::clear() {
  beginResetModel();
  _entries.clear();
  _rows.clear();
  _groupRows.clear();
  _selected.clear();
  _anchorRow = -1;
  std::fill(std::begin(_counts), std::end(_counts), 0);
  endResetModel();
  emit countChanged();
  emit levelCountsChanged();
}

void PhLogPanelModel::setCollapse(bool collapse) {
  if (_collapse == collapse)
    return;
  _collapse = collapse;
  rebuild();
  emit collapseChanged();
}

void PhLogPanelModel::setFilterText(const QString &text) {
  if (_filterText == text)
    return;
  _filterText = text;
  rebuild();
  emit filterTextChanged();
}

void PhLogPanelModel::setShown(Bucket bucket, bool show) {
  if (_shown[bucket] == show)
    return;
  _shown[bucket] = show;
  rebuild();
  emit levelFilterChanged();
}

void PhLogPanelModel::select(int row, int modifiers) {
  if (row < 0 || row >= _rows.size())
    return;

  if (modifiers & Qt::ControlModifier) {
    const int key = _rows[row].first;
    if (!_selected.remove(key))
      _selected.insert(key);
    _anchorRow = row;
  } else if ((modifiers & Qt::ShiftModifier) && _anchorRow >= 0) {
    _selected.clear();
    for (int i = std::min(_anchorRow, row); i <= std::max(_anchorRow, row); ++i)
      _selected.insert(_rows[i].first);
  } else {
    _selected = {_rows[row].first};
    _anchorRow = row;
  }
  emitSelectionChanged();
}

void PhLogPanelModel::selectAll() {
  _selected.clear();
  for (const Row &row : _rows)
    _selected.insert(row.first);
  emitSelectionChanged();
}

void PhLogPanelModel::copySelection() const {
  const QString text = formatRows(true, true);
  if (!text.isEmpty())
    QGuiApplication::clipboard()->setText(text);
}

void PhLogPanelModel::showContextMenu(int row) {
  if (row >= 0 && row < _rows.size() && !_selected.contains(_rows[row].first))
    select(row, Qt::NoModifier);

  const bool hasSelection = !_selected.isEmpty();
  auto *clipboard = QGuiApplication::clipboard();

  QMenu menu(qobject_cast<QWidget *>(QObject::parent()));
  QAction *copy = menu.addAction(tr("Copy"), this, [this] { copySelection(); });
  copy->setShortcut(QKeySequence::Copy);
  copy->setEnabled(hasSelection);
  menu.addAction(
          tr("Copy Message"), this,
          [this, clipboard] { clipboard->setText(formatRows(false, true)); })
      ->setEnabled(hasSelection);
  menu.addAction(
          tr("Copy All"), this,
          [this, clipboard] { clipboard->setText(formatRows(true, false)); })
      ->setEnabled(!_rows.isEmpty());
  menu.addSeparator();
  menu.addAction(tr("Select All"), this, [this] { selectAll(); })
      ->setShortcut(QKeySequence::SelectAll);
  menu.addSeparator();
  menu.addAction(tr("Clear"), this, [this] { clear(); });
  menu.exec(QCursor::pos());
}

PhLogPanelModel::Bucket PhLogPanelModel::bucketOf(int level) {
  if (level >= SPDLOG_LEVEL_ERROR)
    return Error;
  if (level == SPDLOG_LEVEL_WARN)
    return Warning;
  return Info;
}

bool PhLogPanelModel::accepts(const PhLogEntry &entry) const {
  return _shown[bucketOf(entry.level)] &&
         (_filterText.isEmpty() ||
          entry.message.contains(_filterText, Qt::CaseInsensitive));
}

void PhLogPanelModel::rebuild() {
  beginResetModel();
  _rows.clear();
  _groupRows.clear();
  _anchorRow = -1;
  for (int i = 0; i < _entries.size(); ++i)
    if (accepts(_entries[i]))
      addRow(i, false);
  endResetModel();
  emit countChanged();
}

void PhLogPanelModel::addRow(int entryIndex, bool notify) {
  const PhLogEntry &entry = _entries[entryIndex];
  if (_collapse) {
    const auto key = qMakePair(entry.level, entry.message);
    if (auto it = _groupRows.constFind(key); it != _groupRows.cend()) {
      Row &row = _rows[*it];
      row.last = entryIndex;
      ++row.repeat;
      if (notify)
        emit dataChanged(index(*it), index(*it), {TimeRole, RepeatRole});
      return;
    }
    _groupRows.insert(key, static_cast<int>(_rows.size()));
  }

  const int at = static_cast<int>(_rows.size());
  if (notify)
    beginInsertRows({}, at, at);
  _rows.append({entryIndex, entryIndex, 1});
  if (notify) {
    endInsertRows();
    emit countChanged();
  }
}

QString PhLogPanelModel::formatRows(bool withPrefix, bool selectedOnly) const {
  QStringList lines;
  for (const Row &row : _rows) {
    if (selectedOnly && !_selected.contains(row.first))
      continue;
    const PhLogEntry &e = _entries[row.first];
    if (!withPrefix) {
      lines << e.message;
      continue;
    }
    const auto level = spdlog::level::to_string_view(
        static_cast<spdlog::level::level_enum>(e.level));
    QString line = QStringLiteral("%1 [%2] %3")
                       .arg(_entries[row.last].time,
                            QString::fromUtf8(level.data(),
                                              static_cast<int>(level.size())),
                            e.message);
    if (row.repeat > 1)
      line += QStringLiteral(" (x%1)").arg(row.repeat);
    lines << line;
  }
  return lines.join(QLatin1Char('\n'));
}

void PhLogPanelModel::emitSelectionChanged() {
  if (!_rows.isEmpty())
    emit dataChanged(index(0), index(_rows.size() - 1), {SelectedRole});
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

#include "log/PhLogPanelModel.hpp"

#include "PhEditor.hpp"
#include "log/PhLogSettings.hpp"
#include "settings/PhEditorUiState.hpp"
#include "theme/PhTheme.hpp"
#include <core/PhLog.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QClipboard>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QWidget>
#include <algorithm>
#include <utility>

PhLogPanelModel::PhLogPanelModel(QObject *parent) : QAbstractListModel(parent) {
  // Severity tints come from the theme, and the view caches them per row, so
  // re-emit them when the theme changes.
  if (auto *theme = PhEditor::instance().theme())
    connect(theme, &PhTheme::changed, this, [this] {
      if (!_rows.isEmpty())
        emit dataChanged(index(0), index(_rows.size() - 1), {ColorRole});
      emit currentChanged();
    });

  if (const auto *ui = phUiState()) {
    _collapse = ui->logCollapse;
    _shown[Info] = ui->logShowInfo;
    _shown[Warning] = ui->logShowWarnings;
    _shown[Error] = ui->logShowErrors;
    _filterRegex = ui->logFilterRegex;
    for (const auto &category : ui->logHiddenCategories)
      _hiddenCategories.insert(QString::fromStdString(category));
    _detailHeight = ui->logDetailHeight;
  }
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
  const PhLogEntry &e = entry(row.first);
  switch (role) {
  case LevelRole:
    return e.level;
  case TimeRole:
    return entry(row.last).time;
  case MessageRole:
    return e.message;
  case ColorRole:
    return colorForLevel(e.level).name();
  case CategoryRole:
    return e.category;
  case RepeatRole:
    return row.repeat;
  case SelectedRole:
    return _selected.contains(row.first);
  case HasSourceRole:
    return hasSource(e.file);
  }
  return {};
}

QHash<int, QByteArray> PhLogPanelModel::roleNames() const {
  return {
      {LevelRole, "level"},       {TimeRole, "time"},
      {MessageRole, "message"},   {ColorRole, "levelColor"},
      {CategoryRole, "category"}, {RepeatRole, "repeat"},
      {SelectedRole, "selected"}, {HasSourceRole, "hasSource"},
  };
}

QVariantMap PhLogPanelModel::current() const {
  const int row = rowOf(_currentSeq);
  if (row < 0)
    return {};
  const Row &r = _rows[row];
  const PhLogEntry &e = entry(r.first);
  return {
      {"message", e.message},
      {"time", entry(r.last).time},
      {"levelColor", colorForLevel(e.level).name()},
      {"category", e.category},
      {"file", e.file},
      {"fileName", QFileInfo(e.file).fileName()},
      {"line", e.line},
      {"repeat", r.repeat},
      {"hasSource", hasSource(e.file)},
  };
}

void PhLogPanelModel::appendEntry(int level, const QString &time,
                                  const QString &message, const QString &file,
                                  int line) {
  // Placed code is a module; a placed file that is not is a project script.
  QString category =
      QString::fromStdString(PhLog::categoryOf(file.toStdString()));
  if (category.isEmpty() && !file.isEmpty())
    category = QStringLiteral("Script");

  ++_counts[bucketOf(level)];
  if (bucketOf(level) != Info)
    _lastProblem = {{"message", message},
                    {"isError", bucketOf(level) == Error}};
  emit levelCountsChanged();
  if (bucketOf(level) == Error)
    emit errorAppended();
  append({0, level, time, message, category, file, line, false});
}

void PhLogPanelModel::appendTyped(int level, const QString &time,
                                  const QString &message) {
  append({0, level, time, message, QStringLiteral("Prompt"), {}, 0, true});
}

void PhLogPanelModel::append(PhLogEntry added) {
  added.seq = _base + _entries.size();
  _entries.append(std::move(added));
  const PhLogEntry &e = _entries.back();
  if (_categoryCounts[e.category]++ == 0)
    emit categoriesChanged();
  if (accepts(e))
    addRow(e, true);
  trimHistory();
}

void PhLogPanelModel::clear() {
  beginResetModel();
  _base += _entries.size();
  _entries.clear();
  _rows.clear();
  _groupRows.clear();
  _selected.clear();
  _currentSeq = -1;
  _lastProblem.clear();
  std::fill(std::begin(_counts), std::end(_counts), 0);
  _categoryCounts.clear();
  endResetModel();
  emit countChanged();
  emit levelCountsChanged();
  emit categoriesChanged();
  emit currentChanged();
}

void PhLogPanelModel::setCollapse(bool collapse) {
  if (_collapse == collapse)
    return;
  _collapse = collapse;
  persist();
  rebuild();
  emit collapseChanged();
}

void PhLogPanelModel::setFilterText(const QString &text) {
  if (_filterText == text)
    return;
  _filterText = text;
  setFilterRegex(_filterRegex); // recompile
  rebuild();
  emit filterChanged();
}

void PhLogPanelModel::setFilterRegex(bool regex) {
  const bool changed = _filterRegex != regex;
  _filterRegex = regex;
  if (regex) {
    QRegularExpression pattern(_filterText,
                               QRegularExpression::CaseInsensitiveOption);
    _filterValid = pattern.isValid();
    // A half-typed pattern keeps the rows the last valid one chose, so the list
    // does not flash empty on every keystroke.
    if (_filterValid)
      _filterPattern = std::move(pattern);
  } else {
    _filterValid = true;
  }
  if (!changed)
    return;
  persist();
  rebuild();
  emit filterChanged();
}

void PhLogPanelModel::setShown(Bucket bucket, bool show) {
  if (_shown[bucket] == show)
    return;
  _shown[bucket] = show;
  persist();
  rebuild();
  emit levelFilterChanged();
}

void PhLogPanelModel::setCategoryHidden(const QString &category, bool hidden) {
  if (hidden ? !_hiddenCategories.contains(category)
             : _hiddenCategories.remove(category)) {
    if (hidden)
      _hiddenCategories.insert(category);
    persist();
    rebuild();
    emit categoriesChanged();
  }
}

void PhLogPanelModel::setDetailHeight(qreal height) {
  if (qFuzzyCompare(_detailHeight, height))
    return;
  _detailHeight = height;
  persist();
  emit detailHeightChanged();
}

void PhLogPanelModel::select(int row, int modifiers) {
  if (row < 0 || row >= _rows.size())
    return;

  const qint64 key = _rows[row].first;
  const int anchor = rowOf(_currentSeq);
  if (modifiers & Qt::ControlModifier) {
    if (!_selected.remove(key))
      _selected.insert(key);
    _currentSeq = key;
  } else if ((modifiers & Qt::ShiftModifier) && anchor >= 0) {
    // The anchor stays put so the range can be dragged out again.
    _selected.clear();
    for (int i = std::min(anchor, row); i <= std::max(anchor, row); ++i)
      _selected.insert(_rows[i].first);
  } else {
    _selected = {key};
    _currentSeq = key;
  }
  emitSelectionChanged();
  emit currentChanged();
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

void PhLogPanelModel::openSource(int row) {
  if (row < 0)
    row = rowOf(_currentSeq);
  if (row < 0 || row >= _rows.size())
    return;
  const PhLogEntry &e = entry(_rows[row].first);
  if (hasSource(e.file))
    emit sourceRequested(e.file, e.line);
}

void PhLogPanelModel::showContextMenu(int row) {
  if (row >= 0 && row < _rows.size() && !_selected.contains(_rows[row].first))
    select(row, Qt::NoModifier);

  const bool selection = hasSelection();
  auto *clipboard = QGuiApplication::clipboard();

  // Non-blocking: Clear resets the model, and a nested event loop would delete
  // the delegate whose click opened the menu while its handler is still on
  // the stack.
  auto *menuPtr = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menuPtr->setAttribute(Qt::WA_DeleteOnClose);
  QMenu &menu = *menuPtr;
  if (row >= 0 && row < _rows.size()) {
    // By sequence, not row: rows shift while the menu is open.
    const qint64 seq = _rows[row].first;
    QAction *open = menu.addAction(tr("Open Source"), this, [this, seq] {
      if (const int r = rowOf(seq); r >= 0)
        openSource(r);
    });
    open->setEnabled(hasSource(entry(seq).file));
    menu.addSeparator();
  }
  QAction *copy = menu.addAction(tr("Copy"), this, [this] { copySelection(); });
  copy->setShortcut(QKeySequence::Copy);
  copy->setEnabled(selection);
  menu.addAction(
          tr("Copy Message"), this,
          [this, clipboard] { clipboard->setText(formatRows(false, true)); })
      ->setEnabled(selection);
  menu.addAction(
          tr("Copy All"), this,
          [this, clipboard] { clipboard->setText(formatRows(true, false)); })
      ->setEnabled(!_rows.isEmpty());
  menu.addSeparator();
  menu.addAction(tr("Select All"), this, [this] { selectAll(); })
      ->setShortcut(QKeySequence::SelectAll);
  menu.addSeparator();
  menu.addAction(tr("Clear"), this, [this] { clear(); });
  menu.popup(QCursor::pos());
}

void PhLogPanelModel::showCategoryMenu() {
  // Hidden categories are listed even with nothing logged under them now, or
  // there would be no way to show them again.
  QStringList categories = _categoryCounts.keys();
  for (const QString &hidden : std::as_const(_hiddenCategories))
    if (!_categoryCounts.contains(hidden))
      categories << hidden;
  std::sort(categories.begin(), categories.end(),
            [](const QString &a, const QString &b) {
              return a.compare(b, Qt::CaseInsensitive) < 0;
            });

  auto *menuPtr = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menuPtr->setAttribute(Qt::WA_DeleteOnClose);
  QMenu &menu = *menuPtr;
  menu.addAction(tr("Show All"), this,
                 [this] {
                   if (_hiddenCategories.isEmpty())
                     return;
                   _hiddenCategories.clear();
                   persist();
                   rebuild();
                   emit categoriesChanged();
                 })
      ->setEnabled(!_hiddenCategories.isEmpty());
  menu.addSeparator();
  for (const QString &category : std::as_const(categories)) {
    const QString label =
        (category.isEmpty() ? tr("(None)") : category) +
        QStringLiteral("  %1").arg(_categoryCounts.value(category));
    QAction *action = menu.addAction(label);
    action->setCheckable(true);
    action->setChecked(!_hiddenCategories.contains(category));
    connect(action, &QAction::toggled, this, [this, category](bool shown) {
      setCategoryHidden(category, !shown);
    });
  }
  if (categories.isEmpty())
    menu.addAction(tr("No entries"))->setEnabled(false);
  menu.popup(QCursor::pos());
}

PhLogPanelModel::Bucket PhLogPanelModel::bucketOf(int level) {
  if (level >= static_cast<int>(PhLog::Level::Error))
    return Error;
  if (level == static_cast<int>(PhLog::Level::Warn))
    return Warning;
  return Info;
}

int PhLogPanelModel::rowOf(qint64 seq) const {
  const auto it = std::lower_bound(
      _rows.cbegin(), _rows.cend(), seq,
      [](const Row &row, qint64 value) { return row.first < value; });
  return it != _rows.cend() && it->first == seq
             ? static_cast<int>(it - _rows.cbegin())
             : -1;
}

bool PhLogPanelModel::accepts(const PhLogEntry &e) const {
  if ((!e.typed && !_shown[bucketOf(e.level)]) ||
      _hiddenCategories.contains(e.category))
    return false;
  if (_filterText.isEmpty())
    return true;
  return _filterRegex ? _filterPattern.match(e.message).hasMatch()
                      : e.message.contains(_filterText, Qt::CaseInsensitive);
}

bool PhLogPanelModel::hasSource(const QString &file) const {
  // Engine sources exist only where the engine was built, so the link is only
  // offered where it would open something. Cached: a noisy line would stat the
  // same file on every repaint.
  if (file.isEmpty())
    return false;
  auto it = _fileExists.find(file);
  if (it == _fileExists.end())
    it = _fileExists.insert(file, QFileInfo::exists(file));
  return *it;
}

void PhLogPanelModel::rebuild() {
  beginResetModel();
  _rows.clear();
  _groupRows.clear();
  for (const PhLogEntry &e : std::as_const(_entries))
    if (accepts(e))
      addRow(e, false);
  endResetModel();
  emit countChanged();
  emit currentChanged();
}

void PhLogPanelModel::addRow(const PhLogEntry &e, bool notify) {
  if (_collapse && !e.typed) {
    const auto key = qMakePair(e.level, e.message);
    if (auto it = _groupRows.constFind(key); it != _groupRows.cend()) {
      Row &row = _rows[*it];
      row.last = e.seq;
      ++row.repeat;
      if (notify) {
        emit dataChanged(index(*it), index(*it), {TimeRole, RepeatRole});
        if (row.first == _currentSeq)
          emit currentChanged();
      }
      return;
    }
    _groupRows.insert(key, static_cast<int>(_rows.size()));
  }

  const int at = static_cast<int>(_rows.size());
  if (notify)
    beginInsertRows({}, at, at);
  _rows.append({e.seq, e.seq, 1});
  if (notify) {
    endInsertRows();
    emit countChanged();
  }
}

void PhLogPanelModel::trimHistory() {
  const auto *settings = PhSettingsServer::section<PhLogSettings>();
  const int limit = settings ? settings->historyLimit : 0;
  if (limit <= 0 || _entries.size() <= limit)
    return;

  // A tenth at once, so a log that is full does not pay for a removal on
  // every line it appends.
  const qsizetype drop = _entries.size() - limit + limit / 10;
  const qint64 newBase = _base + drop;
  bool categoriesGone = false;
  for (qsizetype i = 0; i < drop; ++i) {
    const PhLogEntry &e = _entries[i];
    if (!e.typed)
      --_counts[bucketOf(e.level)];
    if (--_categoryCounts[e.category] == 0) {
      _categoryCounts.remove(e.category);
      categoriesGone = true;
    }
  }
  _entries.remove(0, drop);
  _base = newBase;
  _selected.removeIf([newBase](qint64 seq) { return seq < newBase; });
  emit levelCountsChanged();
  if (categoriesGone)
    emit categoriesChanged();

  // A collapsed row can lose its first occurrence and keep later ones, which
  // changes what it shows; only a rebuild says that correctly.
  if (_collapse) {
    rebuild();
    return;
  }

  const auto kept = std::lower_bound(
      _rows.cbegin(), _rows.cend(), newBase,
      [](const Row &row, qint64 value) { return row.first < value; });
  const int removed = static_cast<int>(kept - _rows.cbegin());
  if (removed == 0)
    return;
  beginRemoveRows({}, 0, removed - 1);
  _rows.remove(0, removed);
  endRemoveRows();
  emit countChanged();
  if (_currentSeq >= 0 && _currentSeq < newBase)
    emit currentChanged();
}

bool PhLogPanelModel::hasSelection() const {
  return std::any_of(_rows.cbegin(), _rows.cend(), [this](const Row &row) {
    return _selected.contains(row.first);
  });
}

QString PhLogPanelModel::formatRows(bool withPrefix, bool selectedOnly) const {
  QStringList lines;
  for (const Row &row : _rows) {
    if (selectedOnly && !_selected.contains(row.first))
      continue;
    const PhLogEntry &e = entry(row.first);
    if (!withPrefix) {
      lines << e.message;
      continue;
    }
    const std::string_view level =
        PhLog::levelName(static_cast<PhLog::Level>(e.level));
    QString line = QStringLiteral("%1 [%2]").arg(
        entry(row.last).time, QString::fromUtf8(level.data(), level.size()));
    if (!e.category.isEmpty())
      line += QStringLiteral(" [%1]").arg(e.category);
    line += QLatin1Char(' ') + e.message;
    if (!e.file.isEmpty())
      line += QStringLiteral(" (%1:%2)").arg(e.file).arg(e.line);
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

void PhLogPanelModel::persist() {
  auto *ui = phUiState();
  if (!ui)
    return;
  ui->logCollapse = _collapse;
  ui->logShowInfo = _shown[Info];
  ui->logShowWarnings = _shown[Warning];
  ui->logShowErrors = _shown[Error];
  ui->logFilterRegex = _filterRegex;
  QStringList hidden(_hiddenCategories.cbegin(), _hiddenCategories.cend());
  hidden.sort();
  ui->logHiddenCategories.clear();
  for (const QString &category : std::as_const(hidden))
    ui->logHiddenCategories.push_back(category.toStdString());
  ui->logDetailHeight = _detailHeight;
  phPersistUiState();
}

QColor PhLogPanelModel::colorForLevel(int level) {
  const char *token = "log.info";
  switch (static_cast<PhLog::Level>(level)) {
  case PhLog::Level::Trace:
    token = "log.trace";
    break;
  case PhLog::Level::Debug:
    token = "log.debug";
    break;
  case PhLog::Level::Warn:
    token = "log.warn";
    break;
  case PhLog::Level::Error:
    token = "log.error";
    break;
  case PhLog::Level::Critical:
    token = "log.critical";
    break;
  default:
    break;
  }
  auto *theme = PhEditor::instance().theme();
  return theme ? theme->color(QString::fromLatin1(token), QColor("#cccccc"))
               : QColor("#cccccc");
}

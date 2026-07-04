#include "PhConsoleModel.hpp"

#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhEngine.hpp>
#include <PhScriptingServer.hpp>
#include <QVariantMap>
#include <utility>

namespace {
QString toQString(const std::string &s) { return QString::fromStdString(s); }
} // namespace

PhConsoleModel::PhConsoleModel(QObject *parent) : QAbstractListModel(parent) {
  refreshLanguages();
  ensureSession();
}

int PhConsoleModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid())
    return 0;
  return static_cast<int>(_entries.size());
}

QVariant PhConsoleModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 ||
      index.row() >= static_cast<int>(_entries.size()))
    return {};

  const auto &entry = _entries[static_cast<size_t>(index.row())];
  switch (role) {
  case SequenceRole:
    return QVariant::fromValue<qulonglong>(
        static_cast<qulonglong>(entry.sequence));
  case LanguageRole:
    return toQString(entry.language);
  case InputRole:
    return toQString(entry.input);
  case SuccessRole:
    return entry.success;
  case OutputRole:
    return toQString(entry.output);
  case ErrorRole:
    return toQString(entry.error);
  case DiagnosticRole:
    return toQString(entry.diagnostic);
  case StatusRole:
    return entry.success ? QStringLiteral("ok") : QStringLiteral("error");
  default:
    return {};
  }
}

QHash<int, QByteArray> PhConsoleModel::roleNames() const {
  return {
      {SequenceRole, "sequence"},     {LanguageRole, "language"},
      {InputRole, "input"},           {SuccessRole, "success"},
      {OutputRole, "output"},         {ErrorRole, "error"},
      {DiagnosticRole, "diagnostic"}, {StatusRole, "status"},
  };
}

void PhConsoleModel::setLanguage(const QString &language) {
  if (language.isEmpty() || _language == language)
    return;
  resetHistoryNavigation();
  _language = language;
  if (_session)
    _session->setLanguage(_language.toStdString());
  emit languageChanged();
  refreshLanguages();
}

void PhConsoleModel::refreshLanguages() {
  QStringList languages;
  if (auto *scripting =
          PhEngine::getInstance().getSubsystem<PhScriptingServer>()) {
    for (const auto &name : scripting->getRegisteredLanguages()) {
      const QString q = QString::fromStdString(name);
      if (!q.isEmpty() && !languages.contains(q))
        languages.push_back(q);
    }
  }

  languages.sort(Qt::CaseInsensitive);
  if (!languages.contains(_language) && !languages.empty()) {
    _language = languages.contains(QStringLiteral("python"))
                    ? QStringLiteral("python")
                    : languages.front();
    if (_session)
      _session->setLanguage(_language.toStdString());
    emit languageChanged();
  }

  if (_languages != languages) {
    _languages = languages;
    emit languagesChanged();
  }
  setReady(_session && !_language.isEmpty() && _languages.contains(_language));
}

void PhConsoleModel::submit(const QString &code) {
  if (code.trimmed().isEmpty())
    return;

  resetHistoryNavigation();
  if (!ensureSession()) {
    PhConsoleEntry entry;
    entry.sequence = _entries.empty() ? 1 : _entries.back().sequence + 1;
    entry.language = _language.toStdString();
    entry.input = code.toStdString();
    entry.success = false;
    entry.diagnostic = "PhConsoleServer is not available";
    beginInsertRows({}, rowCount(), rowCount());
    _entries.push_back(std::move(entry));
    endInsertRows();
    emit countChanged();
    return;
  }

  const PhConsoleEntry entry = _session->submit(code.toStdString());
  if (_entries.size() + 1 > _session->maxEntries()) {
    resetEntriesFromSession();
    return;
  }

  beginInsertRows({}, rowCount(), rowCount());
  _entries.push_back(entry);
  endInsertRows();
  emit countChanged();
}

QVariantList PhConsoleModel::complete(const QString &code, int cursor) {
  QVariantList items;
  if (!ensureSession())
    return items;

  const PhScriptCompletionResult result =
      _session->complete(code.toStdString(), static_cast<int64_t>(cursor));
  if (!result.success)
    return items;

  for (const PhScriptCompletion &item : result.items) {
    QVariantMap data;
    data.insert(QStringLiteral("text"), toQString(item.text));
    data.insert(QStringLiteral("display"), toQString(item.display));
    data.insert(QStringLiteral("detail"), toQString(item.detail));
    data.insert(QStringLiteral("kind"), toQString(item.kind));
    data.insert(QStringLiteral("replacementStart"),
                static_cast<qlonglong>(item.replacementStart));
    data.insert(QStringLiteral("replacementEnd"),
                static_cast<qlonglong>(item.replacementEnd));
    items.push_back(data);
  }
  return items;
}

QString PhConsoleModel::previousHistory(const QString &draft) {
  if (_entries.empty())
    return draft;

  if (_historyIndex < 0 || _historyIndex >= static_cast<int>(_entries.size())) {
    _historyDraft = draft;
    _historyIndex = static_cast<int>(_entries.size());
  }

  if (_historyIndex > 0)
    --_historyIndex;

  return toQString(_entries[static_cast<size_t>(_historyIndex)].input);
}

QString PhConsoleModel::nextHistory(const QString &draft) {
  if (_entries.empty())
    return draft;
  if (_historyIndex < 0)
    return draft;

  if (_historyIndex + 1 < static_cast<int>(_entries.size())) {
    ++_historyIndex;
    return toQString(_entries[static_cast<size_t>(_historyIndex)].input);
  }

  _historyIndex = -1;
  QString restored = _historyDraft;
  _historyDraft.clear();
  return restored;
}

void PhConsoleModel::resetHistoryNavigation() {
  _historyIndex = -1;
  _historyDraft.clear();
}

void PhConsoleModel::clear() {
  resetHistoryNavigation();
  if (_session)
    _session->clear();
  if (_entries.empty())
    return;
  beginResetModel();
  _entries.clear();
  endResetModel();
  emit countChanged();
}

bool PhConsoleModel::ensureSession() {
  if (_session)
    return true;

  auto *console = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  if (!console) {
    setReady(false);
    return false;
  }

  constexpr const char *sessionId = "editor-python-console";
  _session = console->getSession(sessionId);
  if (!_session)
    _session = console->createSession(sessionId);
  if (!_session) {
    setReady(false);
    return false;
  }

  _session->setLanguage(_language.toStdString());
  resetEntriesFromSession();
  setReady(!_language.isEmpty());
  refreshLanguages();
  return true;
}

void PhConsoleModel::setReady(bool ready) {
  if (_ready == ready)
    return;
  _ready = ready;
  emit readyChanged();
}

void PhConsoleModel::resetEntriesFromSession() {
  if (!_session)
    return;
  resetHistoryNavigation();
  beginResetModel();
  _entries = _session->entries();
  endResetModel();
  emit countChanged();
}

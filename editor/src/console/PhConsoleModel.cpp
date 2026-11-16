#include "console/PhConsoleModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhConsoleServer.hpp>
#include <scripting/PhConsoleSession.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <QVariantMap>
#include <map>
#include <sstream>
#include <utility>
#include <vector>

namespace {
constexpr const char *kEditorConsoleSessionId = "editor-python-console";

QString toQString(const std::string &s) { return QString::fromStdString(s); }

std::string quoteString(const std::string &value) {
  std::string result = "\"";
  for (char ch : value) {
    if (ch == '\\' || ch == '"')
      result.push_back('\\');
    result.push_back(ch);
  }
  result.push_back('"');
  return result;
}

std::string variantDisplayText(const PhVariant &value, int depth = 0) {
  if (!value.isValid())
    return {};
  if (value.isNull())
    return "None";
  if (depth > 4)
    return "...";

  switch (value.getValueType()) {
  case PhVariant::ValueType::BOOL:
    return value.toBool() ? "True" : "False";
  case PhVariant::ValueType::STRING:
    return quoteString(value.toString());
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    return value.toString();
  default:
    break;
  }

  auto sequenceText = [&](const auto &values) {
    std::ostringstream stream;
    stream << "[";
    for (size_t i = 0; i < values.size(); ++i) {
      if (i > 0)
        stream << ", ";
      if constexpr (std::is_same_v<std::decay_t<decltype(values[i])>,
                                   PhVariant>)
        stream << variantDisplayText(values[i], depth + 1);
      else
        stream << variantDisplayText(PhVariant(values[i]), depth + 1);
    }
    stream << "]";
    return stream.str();
  };

  if (auto values = value.getAs<std::vector<PhVariant>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<int>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<double>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<std::string>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::map<std::string, PhVariant>>()) {
    std::ostringstream stream;
    stream << "{";
    bool first = true;
    for (const auto &[key, item] : *values) {
      if (!first)
        stream << ", ";
      first = false;
      stream << quoteString(key) << ": " << variantDisplayText(item, depth + 1);
    }
    stream << "}";
    return stream.str();
  }
  if (auto values = value.getAs<std::map<std::string, int>>()) {
    std::ostringstream stream;
    stream << "{";
    bool first = true;
    for (const auto &[key, item] : *values) {
      if (!first)
        stream << ", ";
      first = false;
      stream << quoteString(key) << ": " << item;
    }
    stream << "}";
    return stream.str();
  }

  auto *typeInfo = PhTypeRegistry::getType(&value.getTypeInfo());
  auto *containerInfo = typeInfo ? typeInfo->getContainerInfo() : nullptr;
  if (!containerInfo)
    return value.toString();

  auto object = value.getObjectRef();
  if (!object)
    return {};

  if (containerInfo->getType() == PhContainerType::Sequential ||
      containerInfo->getType() == PhContainerType::Set) {
    std::ostringstream stream;
    stream << "[";
    const size_t size = containerInfo->getSize(object.get());
    for (size_t i = 0; i < size; ++i) {
      if (i > 0)
        stream << ", ";
      stream << variantDisplayText(containerInfo->getAt(object.get(), i),
                                   depth + 1);
    }
    stream << "]";
    return stream.str();
  }

  if (containerInfo->getType() == PhContainerType::Associative) {
    std::ostringstream stream;
    stream << "{";
    bool first = true;
    for (const auto &key : containerInfo->getKeys(object.get())) {
      if (!first)
        stream << ", ";
      first = false;
      stream << variantDisplayText(key, depth + 1) << ": "
             << variantDisplayText(containerInfo->getValue(object.get(), key),
                                   depth + 1);
    }
    stream << "}";
    return stream.str();
  }

  return value.toString();
}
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
  case ValueRole:
  case ValueTextRole:
    return toQString(variantDisplayText(entry.value));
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
      {OutputRole, "output"},         {ValueRole, "value"},
      {ValueTextRole, "valueText"},   {ErrorRole, "error"},
      {DiagnosticRole, "diagnostic"}, {StatusRole, "status"},
  };
}

void PhConsoleModel::setLanguage(const QString &language) {
  if (language.isEmpty() || _language == language)
    return;
  resetHistoryNavigation();
  _language = language;
  if (_session) {
    _session->setLanguage(_language.toStdString());
    syncSessionPresentation();
  }
  emit languageChanged();
  refreshLanguages();
}

void PhConsoleModel::setPrelude(const QString &prelude) {
  if (_prelude == prelude)
    return;
  _prelude = prelude;
  if (_session)
    _session->setPrelude(_prelude.toStdString());
  emit preludeChanged();
}

void PhConsoleModel::refreshLanguages() {
  QStringList languages;
  QVariantList languageInfos;
  if (auto *scripting = PhEditor::engine().findSubsystem<PhScriptingServer>()) {
    for (const PhScriptLanguageInfo &info :
         scripting->getRegisteredLanguageInfos()) {
      const QString name = QString::fromStdString(info.name);
      if (name.isEmpty() || languages.contains(name))
        continue;
      // A prompt is for a language that can run a line. A compiled one defines
      // classes and nothing else, so offering it here would hand the author a
      // cursor that answers every line with "this language has no expression
      // evaluation" -- an offer the console cannot keep. Which languages can is
      // theirs to say, not a list kept here.
      if (!scripting->languageCaps(info.name).evaluate)
        continue;

      QVariantMap data;
      data.insert(QStringLiteral("name"), name);
      data.insert(QStringLiteral("extension"),
                  QString::fromStdString(info.extension));
      languageInfos.push_back(data);
      languages.push_back(name);
    }
  }

  if (!languages.contains(_language) && !languages.empty()) {
    _language = languages.contains(QStringLiteral("python"))
                    ? QStringLiteral("python")
                    : languages.front();
    if (_session)
      _session->setLanguage(_language.toStdString());
    emit languageChanged();
  }

  if (_languages != languages || _languageInfos != languageInfos) {
    _languages = languages;
    _languageInfos = languageInfos;
    emit languagesChanged();
  }
  setReady(_session && !_language.isEmpty() && _languages.contains(_language));
}

bool PhConsoleModel::runPrelude() {
  if (!ensureSession())
    return false;
  return _session->runPrelude().success;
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

void PhConsoleModel::resetSession() {
  resetHistoryNavigation();

  if (auto *console = PhEditor::engine().findSubsystem<PhConsoleServer>())
    console->closeSession(kEditorConsoleSessionId);

  _session.reset();
  if (!_entries.empty()) {
    beginResetModel();
    _entries.clear();
    endResetModel();
    emit countChanged();
  }

  ensureSession();
}

bool PhConsoleModel::ensureSession() {
  if (_session)
    return true;

  auto *console = PhEditor::engine().findSubsystem<PhConsoleServer>();
  if (!console) {
    setReady(false);
    return false;
  }

  _session = console->getSession(kEditorConsoleSessionId);
  if (!_session)
    _session = console->createSession(kEditorConsoleSessionId);
  if (!_session) {
    setReady(false);
    return false;
  }

  _session->setLanguage(_language.toStdString());
  _session->setPrelude(_prelude.toStdString());
  syncSessionPresentation();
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

void PhConsoleModel::syncSessionPresentation() {
  if (!_session)
    return;

  const QString prompt = toQString(_session->prompt());
  if (_prompt != prompt) {
    _prompt = prompt;
    emit promptChanged();
  }

  const QString prelude = toQString(_session->prelude());
  if (_prelude != prelude) {
    _prelude = prelude;
    emit preludeChanged();
  }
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

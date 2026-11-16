#include "agent/PhAgentTranscriptModel.hpp"

#include <QJsonDocument>
#include <QRegularExpression>

namespace {
constexpr qsizetype kMaxResultLength = 20000;
constexpr qsizetype kSummaryLength = 80;

QString fromJson(const nlohmann::json &json, int indent = 2) {
  if (json.is_null())
    return {};
  if (json.is_string())
    return QString::fromStdString(json.get<std::string>());
  return QString::fromStdString(
      json.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace));
}

// A result is often JSON that travelled as text; show it as JSON.
QString resultText(const nlohmann::json &input) {
  QString text;
  // MCP content blocks, bare or under "content".
  const nlohmann::json &result = input.is_object() &&
                                         input.contains("content") &&
                                         input["content"].is_array()
                                     ? input["content"]
                                     : input;
  if (result.is_array() && !result.empty() && result[0].is_object() &&
      result[0].contains("type")) {
    QStringList parts;
    for (const auto &block : result) {
      const std::string type = block.value("type", std::string());
      parts << (type == "text"
                    ? QString::fromStdString(block.value("text", std::string()))
                    : QStringLiteral("[%1]").arg(QString::fromStdString(type)));
    }
    text = parts.join('\n');
  } else {
    text = fromJson(result);
  }
  const auto parsed = nlohmann::json::parse(text.toStdString(), nullptr, false);
  if (!parsed.is_discarded() && parsed.is_structured())
    text = fromJson(parsed);
  if (text.size() > kMaxResultLength)
    text = text.left(kMaxResultLength) + QStringLiteral("\n…");
  return text;
}

QString kindName(PhAgentEntry::Kind kind) {
  return QString::fromLatin1(phAgentEntryKindName(kind));
}

QString statusName(PhAgentEntry::ToolStatus status) {
  switch (status) {
  case PhAgentEntry::ToolStatus::Running:
    return QStringLiteral("running");
  case PhAgentEntry::ToolStatus::Succeeded:
    return QStringLiteral("succeeded");
  case PhAgentEntry::ToolStatus::Failed:
    return QStringLiteral("failed");
  }
  return {};
}
} // namespace

PhAgentTranscriptModel::PhAgentTranscriptModel(QObject *parent)
    : QAbstractListModel(parent) {}

int PhAgentTranscriptModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(_entries.size());
}

QHash<int, QByteArray> PhAgentTranscriptModel::roleNames() const {
  return {{KindRole, "kind"},
          {TextRole, "text"},
          {MarkdownRole, "markdown"},
          {ContextRole, "context"},
          {AttachmentsRole, "attachments"},
          {ToolIdRole, "toolId"},
          {ToolNameRole, "toolName"},
          {ToolSummaryRole, "toolSummary"},
          {ToolArgsRole, "toolArgs"},
          {ToolResultRole, "toolResult"},
          {ToolStatusRole, "toolStatus"},
          {AwaitingApprovalRole, "awaitingApproval"}};
}

QVariant PhAgentTranscriptModel::data(const QModelIndex &index,
                                      int role) const {
  if (!index.isValid() || index.row() >= rowCount())
    return {};
  const PhAgentEntry &entry = _entries[index.row()];
  switch (role) {
  case KindRole:
    return kindName(entry.kind);
  case TextRole:
    return QString::fromStdString(entry.text);
  case MarkdownRole:
    return linkObjects(QString::fromStdString(entry.text));
  case ContextRole: {
    QVariantList chips;
    if (entry.context.is_array())
      for (const auto &item : entry.context)
        chips << QVariantMap{
            {"id", QString::fromStdString(item.value("id", std::string()))},
            {"name", QString::fromStdString(item.value("name", std::string()))},
            {"type",
             QString::fromStdString(item.value("type", std::string()))}};
    return chips;
  }
  case AttachmentsRole: {
    QVariantList chips;
    if (entry.attachments.is_array())
      for (const auto &item : entry.attachments)
        chips << QVariantMap{
            {"kind", QString::fromStdString(item.value("kind", std::string()))},
            {"name", QString::fromStdString(item.value("name", std::string()))},
            {"bytes", static_cast<double>(item.value("bytes", 0))}};
    return chips;
  }
  case ToolIdRole:
    return QString::fromStdString(entry.toolId);
  case ToolNameRole:
    return QString::fromStdString(entry.toolName);
  case ToolSummaryRole:
    return summarize(entry);
  case ToolArgsRole:
    return entry.toolArgs.is_object() && entry.toolArgs.empty()
               ? QString()
               : fromJson(entry.toolArgs);
  case ToolResultRole:
    return entry.kind == PhAgentEntry::Kind::Retrieval
               ? QString::fromStdString(entry.text)
               : resultText(entry.toolResult);
  case ToolStatusRole:
    return statusName(entry.toolStatus);
  case AwaitingApprovalRole:
    return _awaiting.contains(QString::fromStdString(entry.toolId));
  }
  return {};
}

void PhAgentTranscriptModel::resetEntries(std::vector<PhAgentEntry> entries) {
  beginResetModel();
  _entries = std::move(entries);
  _awaiting.clear();
  endResetModel();
  emit countChanged();
}

void PhAgentTranscriptModel::setEntry(size_t index, const PhAgentEntry &entry) {
  if (index < _entries.size()) {
    _entries[index] = entry;
    const QModelIndex row = this->index(static_cast<int>(index));
    emit dataChanged(row, row);
    return;
  }
  // Entries arrive in order; a gap would mean a lost update, so fill it.
  const int first = static_cast<int>(_entries.size());
  beginInsertRows({}, first, static_cast<int>(index));
  _entries.resize(index);
  _entries.push_back(entry);
  endInsertRows();
  emit countChanged();
}

void PhAgentTranscriptModel::setAwaitingApproval(const QString &toolId,
                                                 bool awaiting) {
  if (awaiting)
    _awaiting.insert(toolId);
  else
    _awaiting.remove(toolId);
  const std::string id = toolId.toStdString();
  for (size_t i = 0; i < _entries.size(); ++i) {
    if (_entries[i].toolId != id)
      continue;
    const QModelIndex row = index(static_cast<int>(i));
    emit dataChanged(row, row, {AwaitingApprovalRole});
  }
}

QString PhAgentTranscriptModel::linkObjects(const QString &markdown) const {
  if (!_namer)
    return markdown;
  static const QRegularExpression uuid(
      QStringLiteral("`?\\b([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-"
                     "9a-f]{12})\\b`?"));

  // Links do not render inside code blocks; leave those lines alone.
  QStringList lines = markdown.split('\n');
  bool inFence = false;
  for (QString &line : lines) {
    if (line.trimmed().startsWith(QStringLiteral("```"))) {
      inFence = !inFence;
      continue;
    }
    if (inFence || !line.contains('-'))
      continue;
    QString out;
    qsizetype last = 0;
    for (auto it = uuid.globalMatch(line); it.hasNext();) {
      const auto match = it.next();
      const QString name = _namer(match.captured(1));
      if (name.isEmpty())
        continue;
      out += line.mid(last, match.capturedStart() - last);
      QString label = name;
      label.replace('[', QStringLiteral("\\["))
          .replace(']', QStringLiteral("\\]"));
      out += QStringLiteral("[%1](phobject:%2)").arg(label, match.captured(1));
      last = match.capturedEnd();
    }
    if (last > 0)
      line = out + line.mid(last);
  }
  return lines.join('\n');
}

QString PhAgentTranscriptModel::summarize(const PhAgentEntry &entry) const {
  if (entry.kind != PhAgentEntry::Kind::Tool || !entry.toolArgs.is_object())
    return {};
  // The arguments that say what the tool acts on, named where possible.
  QStringList parts;
  for (const auto &[key, value] : entry.toolArgs.items()) {
    if (!value.is_string() && !value.is_number() && !value.is_boolean())
      continue;
    QString text = fromJson(value, -1);
    if (value.is_string() && _namer)
      if (const QString name = _namer(text); !name.isEmpty())
        text = name;
    parts << text;
  }
  QString summary = parts.join(QStringLiteral(" · "));
  if (summary.size() > kSummaryLength)
    summary = summary.left(kSummaryLength) + QStringLiteral("…");
  return summary;
}

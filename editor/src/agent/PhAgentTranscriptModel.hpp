#pragma once

#include <ai/PhAgentTranscript.hpp>

#include <QAbstractListModel>
#include <QSet>
#include <functional>
#include <vector>

// The open session's transcript as QML rows. A mirror: entries are folded in
// the engine (PhAgentTranscript) and arrive here whole.
class PhAgentTranscriptModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
  enum Role {
    KindRole = Qt::UserRole + 1,
    TextRole,        // as written
    MarkdownRole,    // assistant text with object ids turned into links
    ContextRole,     // [{ id, name, type, scene }]
    AttachmentsRole, // [{ kind, name, bytes }]
    ToolIdRole,
    ToolNameRole,
    ToolSummaryRole,
    ToolArgsRole,
    ToolResultRole,
    ToolStatusRole, // "running" | "succeeded" | "failed"
    AwaitingApprovalRole,
  };

  // Name of the live object an id refers to, or empty when it names none.
  using ObjectNamer = std::function<QString(const QString &id)>;

  explicit PhAgentTranscriptModel(QObject *parent = nullptr);

  void setObjectNamer(ObjectNamer namer) { _namer = std::move(namer); }

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  void resetEntries(std::vector<PhAgentEntry> entries);
  void setEntry(size_t index, const PhAgentEntry &entry);
  void setAwaitingApproval(const QString &toolId, bool awaiting);

signals:
  void countChanged();

private:
  QString linkObjects(const QString &markdown) const;
  QString summarize(const PhAgentEntry &entry) const;

  std::vector<PhAgentEntry> _entries;
  QSet<QString> _awaiting; // tool ids; may precede their row
  ObjectNamer _namer;
};

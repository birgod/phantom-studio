#pragma once

#include <PhConsoleTypes.hpp>
#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <memory>
#include <vector>

class PhConsoleSession;

class PhConsoleModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(
      QString language READ language WRITE setLanguage NOTIFY languageChanged)
  Q_PROPERTY(QStringList languages READ languages NOTIFY languagesChanged)
  Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
  Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
  enum Roles {
    SequenceRole = Qt::UserRole + 1,
    LanguageRole,
    InputRole,
    SuccessRole,
    OutputRole,
    ValueRole,
    ValueTextRole,
    ErrorRole,
    DiagnosticRole,
    StatusRole,
  };

  explicit PhConsoleModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  QString language() const { return _language; }
  void setLanguage(const QString &language);
  QStringList languages() const { return _languages; }
  bool ready() const { return _ready; }

  Q_INVOKABLE void refreshLanguages();
  Q_INVOKABLE void submit(const QString &code);
  Q_INVOKABLE QVariantList complete(const QString &code, int cursor);
  Q_INVOKABLE QString previousHistory(const QString &draft);
  Q_INVOKABLE QString nextHistory(const QString &draft);
  Q_INVOKABLE void resetHistoryNavigation();
  Q_INVOKABLE void clear();

signals:
  void languageChanged();
  void languagesChanged();
  void readyChanged();
  void countChanged();

private:
  bool ensureSession();
  void setReady(bool ready);
  void resetEntriesFromSession();

  std::shared_ptr<PhConsoleSession> _session;
  std::vector<PhConsoleEntry> _entries;
  QString _language = "python";
  QStringList _languages;
  QString _historyDraft;
  int _historyIndex = -1;
  bool _ready = false;
};

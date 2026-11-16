#pragma once

#include <scripting/PhConsoleTypes.hpp>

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
  Q_PROPERTY(
      QVariantList languageInfos READ languageInfos NOTIFY languagesChanged)
  Q_PROPERTY(QString prompt READ prompt NOTIFY promptChanged)
  Q_PROPERTY(
      QString prelude READ prelude WRITE setPrelude NOTIFY preludeChanged)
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
  QVariantList languageInfos() const { return _languageInfos; }
  QString prompt() const { return _prompt; }
  QString prelude() const { return _prelude; }
  void setPrelude(const QString &prelude);
  bool ready() const { return _ready; }

  Q_INVOKABLE void refreshLanguages();
  Q_INVOKABLE bool runPrelude();
  Q_INVOKABLE void submit(const QString &code);
  Q_INVOKABLE QVariantList complete(const QString &code, int cursor);
  Q_INVOKABLE QString previousHistory(const QString &draft);
  Q_INVOKABLE QString nextHistory(const QString &draft);
  Q_INVOKABLE void resetHistoryNavigation();
  Q_INVOKABLE void clear();
  Q_INVOKABLE void resetSession();

signals:
  void languageChanged();
  void languagesChanged();
  void promptChanged();
  void preludeChanged();
  void readyChanged();
  void countChanged();

private:
  bool ensureSession();
  void setReady(bool ready);
  void syncSessionPresentation();
  void resetEntriesFromSession();

  std::shared_ptr<PhConsoleSession> _session;
  std::vector<PhConsoleEntry> _entries;
  QString _language = "python";
  QStringList _languages;
  QVariantList _languageInfos;
  QString _prompt = ">>> ";
  QString _prelude;
  QString _historyDraft;
  int _historyIndex = -1;
  bool _ready = false;
};

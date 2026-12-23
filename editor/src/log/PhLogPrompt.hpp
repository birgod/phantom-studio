#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <cstdint>

class PhLogPanelModel;

// The line under the log that runs what is typed: a value looked at, or
// changed, while the project runs. What was typed and what came of it are
// entries of the log, among what the engine logged on the way.
//
// There only while a language can run a line: `languages` follows the plugins,
// and the panel shows no prompt while it is empty.
class PH_EDITOR_API PhLogPrompt : public QObject {
  Q_OBJECT
  Q_PROPERTY(QStringList languages READ languages NOTIFY languagesChanged)
  Q_PROPERTY(
      QString language READ language WRITE setLanguage NOTIFY languageChanged)

public:
  explicit PhLogPrompt(PhLogPanelModel *log, QObject *parent = nullptr);
  ~PhLogPrompt() override;

  // Those that evaluate, and that the open project uses.
  QStringList languages() const { return _languages; }
  // Empty while there is none.
  QString language() const { return _language; }
  // One that is not among `languages` is not taken.
  void setLanguage(const QString &language);
  void refreshLanguages();

  Q_INVOKABLE void run(const QString &code);
  // {text, display, detail, kind, replacementStart, replacementEnd} each.
  Q_INVOKABLE QVariantList complete(const QString &code, int cursor);
  // The line before or after the one shown. `draft` is what the prompt holds:
  // it comes back once past the newest.
  Q_INVOKABLE QString previousHistory(const QString &draft);
  Q_INVOKABLE QString nextHistory(const QString &draft);

signals:
  void languagesChanged();
  void languageChanged();

private:
  void say(int level, const QString &message);

  QPointer<PhLogPanelModel> _log;
  QStringList _languages;
  QString _language;
  QStringList _history;
  // The line shown, or the history's size for the draft.
  qsizetype _historyAt = 0;
  QString _draft;
  uint64_t _pluginsConnection = 0;
};

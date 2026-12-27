#pragma once

#include "agent/PhAgentTranscriptModel.hpp"
#include <ai/PhAgentAttachment.hpp>
#include <ai/PhAgentBackend.hpp>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>

class PhAgentSession;
class PhAgentSignIn;
class PhSelectionModel;
struct PhDragItem;

// The Agent panel's side of a PhAgentSession: which session is open, what the
// composer sends with it, and the approvals it waits on. A turn runs on a
// worker thread; entries come back as queued updates to `transcript`.
// Exposed to QML as `agentModel`.
class PhAgentModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(PhAgentTranscriptModel *transcript READ transcript CONSTANT)
  Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

  Q_PROPERTY(QString sessionId READ sessionId NOTIFY sessionChanged)
  Q_PROPERTY(QString sessionTitle READ sessionTitle WRITE setSessionTitle NOTIFY
                 sessionChanged)
  Q_PROPERTY(bool remembersHistory READ remembersHistory NOTIFY sessionChanged)
  Q_PROPERTY(int contextTokens READ contextTokens NOTIFY sessionChanged)
  // [{ id, title, updated }] newest first
  Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)

  Q_PROPERTY(
      QString backend READ backend WRITE setBackend NOTIFY backendChanged)
  Q_PROPERTY(
      QStringList backendNames READ backendNames NOTIFY backendNamesChanged)
  Q_PROPERTY(QString model READ model WRITE setModel NOTIFY modelChanged)
  Q_PROPERTY(QStringList modelNames READ modelNames NOTIFY modelNamesChanged)
  // How each reads: a local provider's models are asset ids.
  Q_PROPERTY(QStringList modelLabels READ modelLabels NOTIFY modelNamesChanged)
  Q_PROPERTY(bool modelLoading READ modelLoading NOTIFY modelLoadingChanged)
  // 0 = ask before edits, 1 = edit automatically (PhAgentApproval)
  Q_PROPERTY(
      int approval READ approval WRITE setApproval NOTIFY approvalChanged)

  Q_PROPERTY(
      QString backendDisplayName READ backendDisplayName NOTIFY backendChanged)
  // The provider has a sign-in of its own (a CLI's login).
  Q_PROPERTY(bool needsSignIn READ needsSignIn NOTIFY backendChanged)
  Q_PROPERTY(bool signedIn READ signedIn NOTIFY signedInChanged)
  Q_PROPERTY(bool awaitingSignInCode READ awaitingSignInCode NOTIFY
                 awaitingSignInCodeChanged)

  // What the next message tells the agent is selected: { id, name, type,
  // scene }, or empty when nothing is (or it was dismissed).
  Q_PROPERTY(
      QVariantMap selectionChip READ selectionChip NOTIFY selectionChipChanged)

  // Files, images and assets going with the next message: [{ name, kind,
  // bytes, preview }].
  Q_PROPERTY(
      QVariantList attachments READ attachments NOTIFY attachmentsChanged)

  // The turn just finished changed the project, and its step is still the one
  // Ctrl+Z would take back.
  Q_PROPERTY(bool canUndoTurn READ canUndoTurn NOTIFY canUndoTurnChanged)

public:
  PhAgentModel(PhSelectionModel *selection, QObject *parent = nullptr);
  ~PhAgentModel() override;

  PhAgentTranscriptModel *transcript() const { return _transcript; }
  bool busy() const { return _busy; }

  QString sessionId() const;
  QString sessionTitle() const;
  void setSessionTitle(const QString &title);
  bool remembersHistory() const;
  int contextTokens() const;
  QVariantList sessions() const { return _sessions; }

  QString backend() const { return _backend; }
  void setBackend(const QString &backend);
  QStringList backendNames() const;
  QString model() const { return _model; }
  void setModel(const QString &model);
  QStringList modelNames() const { return _modelNames; }
  QStringList modelLabels() const { return _modelLabels; }
  bool modelLoading() const { return _modelLoading.load(); }
  int approval() const { return _approval.load(); }
  void setApproval(int approval);

  QString backendDisplayName() const;
  bool needsSignIn() const;
  bool signedIn() const { return _signedIn; }
  bool awaitingSignInCode() const { return _awaitingSignInCode; }

  QVariantMap selectionChip() const { return _selectionChip; }

  Q_INVOKABLE void send(const QString &text);
  Q_INVOKABLE void cancel();
  bool canUndoTurn() const;
  // Take back everything the last turn did, in one step.
  Q_INVOKABLE void undoTurn();
  Q_INVOKABLE void newSession();
  Q_INVOKABLE void openSession(const QString &id);
  Q_INVOKABLE void deleteSession(const QString &id);

  Q_INVOKABLE void approve(const QString &toolId, bool always);
  Q_INVOKABLE void reject(const QString &toolId);

  QVariantList attachments() const { return _attachmentChips; }
  // Each returns what went wrong, or empty. Files become an image or text;
  // anything else is refused rather than pasted in as noise.
  Q_INVOKABLE QString attachFiles(const QStringList &paths);
  // Ask for files and attach them, all in one place: the picker, the reading
  // and what went wrong belong together.
  Q_INVOKABLE void attachFromDialog();
  // Project assets dragged from the asset browser: attached by id, so the
  // agent opens them with the asset tools rather than reading their bytes.
  Q_INVOKABLE QString attachDropped(const QString &descriptor);
  // The clipboard's image (a screenshot), if it holds one.
  Q_INVOKABLE QString attachClipboardImage();
  Q_INVOKABLE bool clipboardHasImage() const;
  Q_INVOKABLE void removeAttachment(int index);

  Q_INVOKABLE void dismissSelection();
  // phobject:<id> selects the object; anything else opens externally.
  Q_INVOKABLE void openLink(const QString &link);
  Q_INVOKABLE void copyText(const QString &text);
  Q_INVOKABLE void refreshModels();

  Q_INVOKABLE void checkSignIn();
  Q_INVOKABLE void signIn();
  Q_INVOKABLE void submitSignInCode(const QString &code);

  // The store lives in the project, so a new project starts a new session.
  void projectChanged();

signals:
  void busyChanged();
  void sessionChanged();
  void sessionsChanged();
  void backendChanged();
  void backendNamesChanged();
  void modelChanged();
  void modelNamesChanged();
  void modelLoadingChanged();
  void approvalChanged();
  void signedInChanged();
  void awaitingSignInCodeChanged();
  void selectionChipChanged();
  void canUndoTurnChanged();
  void attachmentsChanged();

private:
  struct Pending {
    std::string toolName;
    std::optional<bool> decision;
  };

  void loadSettings();
  void writeSetting(const char *property);
  void adoptSession(std::unique_ptr<PhAgentSession> session);
  void refreshSessions();
  void refreshSelectionChip();
  QString addAttachment(PhAgentAttachment attachment);
  QString attachDroppedItem(const PhDragItem &item);
  bool requestApproval(const PhAgentToolUse &use);
  void resolve(const QString &toolId, bool decision, bool always);
  void releaseApprovals();
  void joinWorker();
  void endTurn();
  PhAgentSignIn *signInFlow();
  QString nameOfObject(const QString &id) const;

  PhSelectionModel *_selection = nullptr;
  PhAgentTranscriptModel *_transcript = nullptr;
  PhAgentSignIn *_signIn = nullptr;
  uint64_t _settingsCallback = 0;
  uint64_t _providerCallback = 0;

  std::unique_ptr<PhAgentSession> _session;
  std::thread _worker;
  std::atomic<bool> _turnRunning{false}; // _worker is at it
  bool _busy = false;
  QVariantList _sessions;

  QString _backend;
  QString _model;
  QStringList _modelNames;
  QStringList _modelLabels;
  std::thread _modelWorker;
  std::stop_source _modelStop;
  std::atomic<bool> _modelLoading{false};
  std::atomic<bool> _modelRefreshPending{false};
  std::atomic<int> _approval{0};
  bool _signedIn = true;
  bool _awaitingSignInCode = false;

  // Where the history stood before this turn, and where the turn left it. The
  // turn is undoable only while nothing has happened since.
  size_t _historyBeforeTurn = 0;
  size_t _historyAfterTurn = 0;
  uint64_t _historyCallback = 0;

  QVariantMap _selectionChip;
  std::vector<PhAgentAttachment> _attachments;
  QVariantList _attachmentChips;
  std::string _dismissedObject; // hidden until the selection changes

  std::mutex _approvalMutex;
  std::condition_variable _approvalCv;
  std::unordered_map<std::string, Pending> _pending; // by tool id
  std::set<std::string> _alwaysAllowed;              // tool names, per session
  bool _approvalsReleased = false;
};

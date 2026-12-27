#pragma once

#include <QObject>
#include <QString>
#include <string>
#include <thread>

// Drives a provider's PhAiSignIn for the Agent panel. The flow belongs to the
// provider and blocks, so it runs off the GUI thread; what it asks for (a page
// to open, a code to paste) and how it ended come back as signals. Ended early
// when another provider is set, or this one goes.
class PhAgentSignIn : public QObject {
  Q_OBJECT

public:
  explicit PhAgentSignIn(QObject *parent = nullptr);
  ~PhAgentSignIn() override;

  // By name: the provider is only held while it is asked. One that needs no
  // sign-in counts as signed in.
  void setProvider(const QString &name);

  void checkStatus(); // emits statusChanged
  void signIn();      // opens the browser when asked, then re-checks
  void submitCode(const QString &code);

signals:
  void statusChanged(bool signedIn, const QString &detail);
  void codeRequested(); // the browser is open; waiting for the pasted code
  void finished();

private:
  bool needed() const;

  std::string _provider;
  // Both end promptly when stopped, so they are waited for.
  std::jthread _status;
  std::jthread _login;
};

#pragma once

#include <QObject>
#include <QString>
#include <memory>

class PhAiSignIn;

// Drives a provider's PhAiSignIn for the Agent panel. The flow belongs to the
// provider and blocks, so it runs off the GUI thread; what it asks for (a page
// to open, a code to paste) and how it ended come back as signals.
class PhAgentSignIn : public QObject {
  Q_OBJECT

public:
  explicit PhAgentSignIn(QObject *parent = nullptr);
  ~PhAgentSignIn() override;

  // Null when the provider needs no sign-in. Ends a flow still running for
  // the previous one.
  void setSignIn(std::shared_ptr<PhAiSignIn> signIn);

  void checkStatus(); // emits statusChanged
  void signIn();      // opens the browser when asked, then re-checks
  void submitCode(const QString &code);

signals:
  void statusChanged(bool signedIn, const QString &detail);
  void codeRequested(); // the browser is open; waiting for the pasted code
  void finished();

private:
  std::shared_ptr<PhAiSignIn> _signIn;
};

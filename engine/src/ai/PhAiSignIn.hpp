#pragma once

#include <functional>
#include <stop_token>
#include <string>

// A sign-in a provider needs before it can run, such as a CLI agent's own
// login. Blocking: the editor runs it on a worker thread and shows where it
// stands. The provider owns the flow; the frontend only opens what it is told
// to open and passes back what the person pastes.
//
// Header-only, so not PH_API, as PhPlugin is not: no engine source defines
// it, and a dllimport class has its implicit constructor and destructor
// imported from PhEngine, which then never exports them.
class PhAiSignIn {
public:
  struct Status {
    bool signedIn = false;
    std::string detail; // the account, or why not
  };
  // What the flow asks of the person, called on the signIn() thread.
  struct Prompts {
    std::function<void(const std::string &url)> openUrl;
    std::function<void()> requestCode; // waiting for submitCode()
  };

  virtual ~PhAiSignIn() = default;

  // Both end early when `stop` is asked, on any thread: the provider going
  // waits for them.
  virtual Status status(std::stop_token stop) = 0;
  // Returns when the flow has ended, however it ended; status() says how.
  virtual void signIn(const Prompts &prompts, std::stop_token stop) = 0;
  // Any thread, while signIn() runs.
  virtual void submitCode(const std::string &code) = 0;
};

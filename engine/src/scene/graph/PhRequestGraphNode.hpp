#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <stop_token>

// How one attempt at a request went.
enum class PhRequestOutcome {
  Done,
  // It would fail again: a wrong address, a statement that does not parse,
  // nothing to ask.
  Failed,
  // The other side may only have been busy or away: ask again.
  TryAgain,
};

// Base for nodes that ask something outside for an answer -- a server, a
// model, a database -- and may be told to ask again when it fails.
//
// Subclass contract, on top of PhAsyncGraphNode's: runRequest() is one
// attempt, on a worker thread, and reads what prepareJob() took without using
// it up, as it may be called again. Its destructor calls onStop(): the job
// uses the subclass's members, and ends before they go.
class PH_API PhRequestGraphNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRequestGraphNode();
  ~PhRequestGraphNode() override;

  // How many more times it asks after an attempt that says TryAgain.
  int retries() const;
  void setRetries(int retries);
  // Seconds before the first of them; each one after waits twice as long.
  float retryDelay() const;
  void setRetryDelay(float seconds);
  // How many attempts the last finished request took.
  int attempts() const;

protected:
  virtual PhRequestOutcome runRequest() = 0;
  // Set when the node is stopped with a request under way.
  std::stop_token stopToken() const;
  // From runRequest(): the other side said when to ask again (Retry-After),
  // so the next attempt is no sooner than that.
  void askAgainAfter(float seconds);

  void runJob() final;
  void onStart() override;
  void onStop() override;
};

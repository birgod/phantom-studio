#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhVariant.hpp"
#include <future>
#include <string>

enum class PhAsyncTriggerPolicy {
  IgnoreWhileRunning,
  RunAfterFinish,
};

// Base for graph nodes whose work is slow (network, ML inference, AI APIs) and
// must not block the per-frame process() pass. The job runs on a worker thread
// via std::future; results are published back on the graph thread once ready.
//
// Subclass contract (all called on the graph thread except runJob):
//   prepareJob()   - decide whether to launch and snapshot inputs into members;
//                    return true to start a job (only called while idle)
//   runJob()       - the heavy work on a worker thread; write results to
//   members publishResult()- once, after completion: move results to output
//   ports onProcessTick()- every frame: emit live/last outputs and status
//   (optional) onAsyncReset() - on (re)start: clear snapshot/result state
//   (optional)
//
// Members written by runJob must be distinct from those read in onProcessTick;
// the future synchronizes runJob -> publishResult so those need no locking.
class PH_API PhAsyncGraphNode : public PhGraphNode {
private:
  std::future<void> _pending;
  std::string _lastTrigger;
  bool _hasTrigger = false;
  bool _hasDeferredTrigger = false;
  PhAsyncTriggerPolicy _triggerPolicy = PhAsyncTriggerPolicy::RunAfterFinish;

public:
  using PhGraphNode::PhGraphNode;
  ~PhAsyncGraphNode() override;

  void process() final;
  bool needsGraphTick() const override;

  PhAsyncTriggerPolicy triggerPolicy() const;
  void setTriggerPolicy(PhAsyncTriggerPolicy policy);
  bool running() const;
  bool deferredTriggerPending() const;

protected:
  virtual bool prepareJob() = 0;
  virtual void runJob() = 0;
  virtual void publishResult() = 0;
  virtual void onProcessTick() {}
  virtual void onAsyncReset() {}

  bool isRunning() const { return running(); }

  // Common "trigger input" semantics: skip the initial empty value, then fire
  // on every change. Call from prepareJob() with the trigger port's value.
  bool detectTrigger(const PhVariant &value);

  void onStart() override;
  void onStop() override;

private:
  PhVariant currentTriggerValue() const;
  void observeTriggerWhileRunning();
  void waitForJob();
};

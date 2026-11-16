#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphTriggerState.hpp"

#include <future>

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
//
// A script may be the subclass instead, implementing the same four by name.
// The engine fills its input members before prepareJob and reads its output
// members after publishResult, which is the same snapshot/publish contract
// written above -- so a script only has to write the work.
//
//     class Fetch(PhAsyncGraphNode):
//         url: str = input_port("")
//         body: str = output_port("")
//         go: PhExec = input_port()
//
//         def prepare_job(self) -> bool:
//             return bool(self.url)          # graph thread
//
//         def run_job(self) -> None:
//             self.body = http_get(self.url) # WORKER THREAD
//
// run_job runs off the graph thread, so it must touch nothing but its own
// members: no scene objects, no other nodes, no ports. That is the same rule a
// C++ node kind follows here, and the reason the snapshot happens first.
class PH_API PhAsyncGraphNode : public PhGraphNode {
private:
  std::future<void> _pending;
  PhGraphTriggerState _trigger;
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

  // Extension points, for a C++ node kind and for a script alike. Not pure
  // virtual any more: a script class *is* the subclass, and it arrives after
  // the object was built, so there is nothing for the compiler to force. One
  // that implements none of them is a node that does nothing, which is the
  // honest answer to a class that says nothing.
  //
  // Public for the same reason the lifecycle hooks on PhSceneObject are: an
  // extension point is declared to the reflection system, and a registration
  // is not a member of anything.
  virtual bool prepareJob();
  virtual void runJob();
  virtual void publishResult();
  virtual void onProcessTick();
  virtual void onAsyncReset();

protected:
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

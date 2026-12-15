#include "scene/graph/PhAsyncGraphNode.hpp"

#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scripting/PhScriptHook.hpp"

#include <chrono>

PhAsyncGraphNode::~PhAsyncGraphNode() { waitForJob(); }

void PhAsyncGraphNode::process() {
  // Collect a finished job (future.get() synchronizes runJob -> publishResult).
  if (_pending.valid() &&
      _pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    observeTriggerWhileRunning();
    _pending.get();
    publishResult();
    onProcessTick();
    return;
  }

  if (_pending.valid()) {
    observeTriggerWhileRunning();
    onProcessTick();
    return;
  }

  // Launch a new job only while idle.
  if (prepareJob()) {
    _hasDeferredTrigger = false;
    // A run sleeps while its nodes work.
    const auto run = getGraph() ? getGraph()->run() : nullptr;
    _pending = std::async(std::launch::async, [this, run] {
      // A step has a deadline; a job only has to finish. The threads an
      // inference library starts from here, and a process (a CLI agent),
      // inherit the priority on Linux. Put back after: std::async may run
      // on a pooled thread (MSVC).
      PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
      struct Restore {
        std::shared_ptr<PhGraphRun> run;
        ~Restore() {
          PhThread::setCurrentThreadPriority(PhThread::Priority::Normal);
          if (run)
            run->wake();
        }
      } restore{run};
      runJob();
    });
  } else if (_hasDeferredTrigger) {
    _hasDeferredTrigger = false;
  }

  onProcessTick();
}

bool PhAsyncGraphNode::needsGraphTick() const {
  return _pending.valid() || _hasDeferredTrigger;
}

PhAsyncTriggerPolicy PhAsyncGraphNode::triggerPolicy() const {
  return _triggerPolicy;
}

void PhAsyncGraphNode::setTriggerPolicy(PhAsyncTriggerPolicy policy) {
  if (_triggerPolicy == policy)
    return;
  _triggerPolicy = policy;
  notifyPropertyChanged("triggerPolicy");
}

bool PhAsyncGraphNode::running() const { return _pending.valid(); }

bool PhAsyncGraphNode::deferredTriggerPending() const {
  return _hasDeferredTrigger;
}

// The four hooks, when nothing native overrides them: the object's script is
// the subclass. The port <-> member moves sit either side of the job, matching
// what the contract asks a C++ kind to do by hand.
bool PhAsyncGraphNode::prepareJob() {
  syncScriptInputs();
  return phCallScriptHookFor<bool>(this, "prepareJob").value_or(false);
}

void PhAsyncGraphNode::runJob() {
  // On a worker thread. Nothing here may touch the scene -- the script's own
  // members are all it has, which is why the inputs were copied in first.
  phCallScriptHook(this, "runJob");
}

void PhAsyncGraphNode::publishResult() {
  phCallScriptHook(this, "publishResult");
  syncScriptOutputs();
}

void PhAsyncGraphNode::onProcessTick() {
  phCallScriptHook(this, "onProcessTick");
}

void PhAsyncGraphNode::onAsyncReset() {
  phCallScriptHook(this, "onAsyncReset");
}

bool PhAsyncGraphNode::detectTrigger(const PhVariant &value) {
  return _trigger.detect(value);
}

void PhAsyncGraphNode::onStart() {
  waitForJob();
  _trigger.reset();
  _hasDeferredTrigger = false;
  onAsyncReset();
}

void PhAsyncGraphNode::onStop() { waitForJob(); }

void PhAsyncGraphNode::waitForJob() {
  if (_pending.valid())
    _pending.wait();
  _pending = {};
}

PhVariant PhAsyncGraphNode::currentTriggerValue() const {
  auto inputs = getInputs();
  return inputs.empty() ? PhVariant() : inputs.front()->value();
}

void PhAsyncGraphNode::observeTriggerWhileRunning() {
  const PhVariant value = currentTriggerValue();
  if (!value.isValid() || !_trigger.observed())
    return;

  if (_triggerPolicy == PhAsyncTriggerPolicy::IgnoreWhileRunning) {
    if (_trigger.changed(value))
      _trigger.observe(value);
    _hasDeferredTrigger = false;
    return;
  }

  if (_triggerPolicy != PhAsyncTriggerPolicy::RunAfterFinish)
    return;

  _hasDeferredTrigger = _trigger.changed(value);
}

PH_REGISTRATION {
  PhType<PhAsyncGraphNode>("AsyncGraphNode")
      .module("SceneGraph")
      .constructor<>()
      // A script may be the subclass. Its work runs on a worker thread, which
      // is the whole point of this base and the one thing it has to be told
      // about (see the header).
      .scriptable()
      .base_class<PhGraphNode>()
      .virtual_method("prepareJob", &PhAsyncGraphNode::prepareJob)
      .virtual_method("runJob", &PhAsyncGraphNode::runJob)
      .virtual_method("publishResult", &PhAsyncGraphNode::publishResult)
      .virtual_method("onProcessTick", &PhAsyncGraphNode::onProcessTick)
      .virtual_method("onAsyncReset", &PhAsyncGraphNode::onAsyncReset)
      .begin_enum<PhAsyncTriggerPolicy>("AsyncTriggerPolicy")
      .value("IgnoreWhileRunning", PhAsyncTriggerPolicy::IgnoreWhileRunning)
      .value("RunAfterFinish", PhAsyncTriggerPolicy::RunAfterFinish)
      .end_enum()
      .property(
          "triggerPolicy",
          [](const PhAsyncGraphNode &n) {
            return static_cast<int>(n.triggerPolicy());
          },
          [](PhAsyncGraphNode &n, int v) {
            n.setTriggerPolicy(static_cast<PhAsyncTriggerPolicy>(v));
          })
      .meta(PhMeta::Enum, "AsyncTriggerPolicy")
      .readonly_property("running", &PhAsyncGraphNode::running)
      .readonly_property("deferredTriggerPending",
                         &PhAsyncGraphNode::deferredTriggerPending);
}

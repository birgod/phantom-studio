#pragma once

#include "graph/PhGroupNode.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhGraphExecutor;
class PhGraphInputNode;
class PhGraphRun;
struct PhGraphSignature;

// A node whose contents run as a Task: a Graph Input and Outputs in them say
// what it takes and gives, "start" begins them with what its pins have, and
// they step with this graph in nodes of their own until a Graph Output's
// "finish", a failure nothing takes up, or "cancel" -- which lets them clean up
// first (PhGraphTask).
class PH_API PhGraphTaskNode : public PhGroupNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  friend class PhStateMachineNode;

public:
  explicit PhGraphTaskNode(const std::string &name);
  ~PhGraphTaskNode() override;

  // The Task `node` is in: what steps it, rather than its graph. Null when
  // none.
  static PhGraphTaskNode *taskAround(const PhGraphNode &node);
  // What its contents take and give.
  virtual const PhGraphSignature &signature() const = 0;

  // Whether its Task goes on, clean-up included.
  bool isGoing() const override;
  // Whether it goes on only to clean up.
  bool isStopping() const;
  // Ends it once it has cleaned up; "cancelled" says when.
  void cancel() override;
  // Fires an input that is a pulse from outside any graph, as a wire would:
  // "start", "cancel" or one it declares.
  virtual void pulse(const std::string &input);
  std::shared_ptr<PhGraphRun> taskRun() const;
  PhGraphExecutor &executor();

  PhVariant slotFallback(const PhGraphInterfaceSlot &slot) const override;
  bool needsGraphTick() const override { return isGoing(); }
  // Its Task steps its contents; the graph doing so too would step them twice.
  bool playsDriven() const override { return false; }
  std::string failureMessage() const override;

protected:
  // Run every step, and again in the same one for a pulse that comes later in
  // it, while its contents run as a Task.
  void processTask();
  // The Graph Input its contents start from; null when they have none.
  PhGraphInputNode *inputNode() const;
  // The pins a Task has beside what it declares, and what it declares; returns
  // the names of the absent ones kept.
  std::vector<std::string>
  syncTaskPins(const std::vector<std::string_view> &inputs,
               const std::vector<std::string_view> &outputs,
               PhAbsentPin absent);
  // Ties its declared pins to the Graph Input's and Outputs' inside.
  void bindFaces();
  // How many times its contents have stepped.
  uint64_t steps() const;
  // Its contents were made anew: the next start needs no renew().
  void contentsAreNew();

  // Makes its contents anew before a start, when they have run before.
  virtual void renew() {}
  // Why it cannot start at all (its graph is wrong); a start then fails so.
  virtual std::string whyNotStart() const { return {}; }
  // Whether `part`, a part in it that runs apart, may start now.
  virtual bool admits(PhGraphTaskNode & /*part*/) { return true; }
  // After each step of its contents, before it is told whether it is over.
  virtual void stepped() {}
  // Once a start of it is over.
  virtual void ended() {}

  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  bool takePulse(const std::string &input);
  void startTask();
  void stepTask(double deltaTime);
  void showOutputs();
};

#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhGraphExecutor;
class PhGraphInputNode;
class PhGraphRun;
struct PhGraphDefinition;
struct PhGraphParameter;

// Another graph of the project, used as one node. Its pins are what that
// graph's Graph Input and Outputs declare, and its contents are made from the
// file: they are not this graph's, are not saved with it, and are made again
// when the file changes. Many nodes may be one graph, each with values of its
// own.
//
// A Continuous graph is spliced in as a group's contents are, and steps with
// the rest. One that runs per event is called: "start" runs it once
// (PhGraphRunServer), and "done" or "failed", with "error", tells how it
// ended.
//
// A Task is started, steps with this graph in nodes it has to itself until it
// is over (PhGraphTask), and can be cancelled. Every start begins with fresh
// nodes; those of the last one stay to be looked at.
class PH_API PhGraphReferenceNode : public PhGroupNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphReferenceNode();
  ~PhGraphReferenceNode() override;

  // The graph, by its asset's id or its path.
  const std::string &asset() const;
  void setAsset(const std::string &graph);
  std::string graphChoices() const;
  // The graph as this node has it; null before it is in one.
  const std::shared_ptr<const PhGraphDefinition> &definition() const;
  // What its graph says of an input; null for a pin it does not declare.
  const PhGraphParameter *input(const std::string &name) const;
  // Fires an input that is a pulse from outside any graph, where no wire does.
  void pulse(const std::string &input);
  // How often an output that is a pulse has fired, for whoever has no wire on
  // it: a wire is led past the pin itself.
  uint64_t pulses(const std::string &output) const;
  // Gives it the pins of its graph, which otherwise come as it is put in one.
  void readPins();

  // Why it is not there, or not whole.
  PhDiagnostic status() const;

  // Makes the contents again when the graph, or one it has as a part, was read
  // again since; returns whether it did.
  bool refresh();
  // Lets go of the pins the graph no longer has and nothing is wired to. Once
  // the wires are there: with them still to come, every pin looks unwired.
  void dropAbsentPins();

  // The Task `node` is in: what steps it, rather than its graph. Null when
  // none.
  static PhGraphReferenceNode *taskAround(const PhGraphNode &node);
  // Whether its Task goes on, clean-up included.
  bool isGoing() const override;
  // Ends it once it has cleaned up; "cancelled" says when.
  void cancel() override;
  std::shared_ptr<PhGraphRun> taskRun() const;
  PhGraphExecutor &executor();

  void setGraph(PhGraphScene *graph) override;
  PhVariant slotFallback(const PhGraphInterfaceSlot &slot) const override;
  bool ownsContents() const override { return false; }
  bool runsApart() const override;
  void process() override;
  bool needsGraphTick() const override { return isGoing(); }
  std::string failureMessage() const override;

protected:
  bool playsDriven() const override { return !runsApart(); }
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  void build();
  void makeContents();
  PhGraphInputNode *inputNode() const;
  bool takePulse(const std::string &input);
  void startTask();
  void stepTask(double deltaTime);
  void showOutputs();
  bool keepsItsCall();
  void syncPins(PhAbsentPin absent);
  bool isInsideItself(const std::string &assetId) const;
};

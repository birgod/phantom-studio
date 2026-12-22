#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class PhGraphContainer;
class PhGraphNode;
class PhGraphPort;
class PhGraphRun;
class PhContainerNode;

struct PhGraphFrameContext {
  double deltaTime = 0.0;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
};

struct PhGraphExecutionLimits {
  size_t maxExecEventsPerTick = 1024;
};

// The nodes that step together with those of `contents`: theirs and their
// groups', down to what runs apart (PhContainerNode::runsApart).
PH_API std::vector<PhGraphNode *>
phNodesSteppedWith(const PhGraphContainer &contents);

// Steps the nodes of one container, the groups in it spliced in.
class PH_API PhGraphExecutor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // `face` is the node the contents are in, when they run apart from the graph
  // around it: what it was given is read through its inputs.
  explicit PhGraphExecutor(PhGraphContainer &contents,
                           PhContainerNode *face = nullptr);
  ~PhGraphExecutor();

  PhGraphExecutor(const PhGraphExecutor &) = delete;
  PhGraphExecutor &operator=(const PhGraphExecutor &) = delete;
  PhGraphExecutor(PhGraphExecutor &&) = delete;
  PhGraphExecutor &operator=(PhGraphExecutor &&) = delete;

  void processAll();
  void processNode(PhGraphNode *node);
  void update(const PhGraphFrameContext &context);
  // Brings what is on the node's inputs up to date without running it: what a
  // pulse wrote in the last of a step reaches a pin in the next one.
  void readInputs(PhGraphNode &node);

  // Send on the pulses a node put on its exec outputs from outside the graph's
  // own run -- a remote tool, the console, a test calling trigger(). Within a
  // run they are picked up as it finishes; outside one they go at once, as
  // the Trigger button's processNode does.
  void routePulses(PhGraphNode &node);
  // The same, sent on in the next step.
  void notePulses(PhGraphNode &node);

  // The moment, on the mix clock (PhAudioServer::mixTime), that players started
  // by this step start at: one per step, so everything one pulse starts --
  // here or in another scene -- starts on the same sample. A little ahead of
  // now, for the commands to arrive first. Negative with no mixer.
  double startMoment();
  static constexpr double kStartLead = 0.1;

  // Recompile and publish the signal chains if the topology changed, or the
  // buses they play to did. Called by update(); public so a test can drive it
  // without a frame.
  //
  // They are heard for as long as the graph plays: reset(), a run and the end
  // of the executor take them off the mixer.
  void syncSignalChain();
  PhGraphExecutionLimits executionLimits() const;
  void setExecutionLimits(const PhGraphExecutionLimits &limits);
  // The run the graph is the instance of: told of a failure nothing takes up,
  // and no signal chain is built -- the one heard is the playing graph's.
  void setRun(std::shared_ptr<PhGraphRun> run);
  // Drops the pulses waiting to come from or go to a pin that is leaving the
  // graph.
  void forgetPulses(const PhGraphPort *port);
  // Whether nodes are being run: what they are must not change until the step
  // is over.
  bool isStepping() const;
  // Whether a pulse is waiting to be delivered.
  bool hasPulses() const;

  // Ends what was under way: the pulses waiting go, and from here on only what
  // a followed node leads to is run by one. Values still flow. Until reset().
  void holdPulses();
  void follow(PhGraphNode &node);
  // Whether what is followed has nothing left to do.
  bool isQuiet() const;
  // Nothing waits, and the pulses given before are over.
  void reset();
  // As reset(), before the nodes start again; what they fired is forgotten.
  void startOver();
};

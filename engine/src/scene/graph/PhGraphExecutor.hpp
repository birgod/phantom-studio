#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

class PhGraphScene;
class PhGraphNode;
class PhGraphPort;
class PhGraphRun;

struct PhGraphFrameContext {
  double deltaTime = 0.0;
  double sceneTime = 0.0;
  uint64_t frameIndex = 0;
};

struct PhGraphExecutionLimits {
  size_t maxExecEventsPerTick = 1024;
};

class PH_API PhGraphExecutor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphExecutor();
  ~PhGraphExecutor();

  PhGraphExecutor(const PhGraphExecutor &) = delete;
  PhGraphExecutor &operator=(const PhGraphExecutor &) = delete;
  PhGraphExecutor(PhGraphExecutor &&) = delete;
  PhGraphExecutor &operator=(PhGraphExecutor &&) = delete;

  void processAll(PhGraphScene &scene);
  void processNode(PhGraphScene &scene, PhGraphNode *node);
  void update(PhGraphScene &scene, const PhGraphFrameContext &context);

  // Send on the pulses a node put on its exec outputs from outside the graph's
  // own run -- a remote tool, the console, a test calling trigger(). Within a
  // run they are picked up as it finishes; outside one they go at once, as
  // the Trigger button's processNode does.
  void routePulses(PhGraphScene &scene, PhGraphNode &node);

  // The moment, on the mix clock (PhAudioServer::mixTime), that players started
  // by this step start at: one per step, so everything one pulse starts --
  // here or in another scene -- starts on the same sample. A little ahead of
  // now, for the commands to arrive first. Negative with no mixer.
  double startMoment();
  static constexpr double kStartLead = 0.1;

  // Recompile and publish the signal chain if the topology changed. Called by
  // update(); public so a test can drive it without a frame.
  void syncSignalChain(PhGraphScene &scene);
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
  void reset();
};

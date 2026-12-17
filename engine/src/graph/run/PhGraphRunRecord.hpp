#pragma once

#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhGraphNode;

// A State Machine going from one state to the next.
struct PH_API PhGraphRunTransition {
  double at = 0.0; // seconds since the run started
  // The state before; empty for the first.
  std::string from;
  std::string to;
  // The pin whose pulse led there, as "<node>.<pin>".
  std::string via;
};

// What one node did in a run.
struct PH_API PhGraphRunStep {
  // As the graph's file has it.
  std::string nodeId;
  std::string nodeName;
  // Inside a For Each, which of its items, from 0; "2/0" is the first of the
  // inner one's in the third of the outer one's. Empty for a node of the graph.
  std::string item;
  // Running, Succeeded, Failed, or Stopped: at work when the run ended.
  PhGraphRunState state = PhGraphRunState::Succeeded;
  double startedAt = 0.0; // seconds since the run started
  double duration = 0.0;  // seconds at work
  // How many times it ran; 0 when it only had its values before the event.
  int64_t runs = 0;
  // How many times it asked, where it may ask again (PhRequestGraphNode).
  int64_t attempts = 0;
  std::string error;
  // Objects of the pins' values by name, what is too large cut short.
  PhVariant inputs;
  PhVariant outputs;
  // The exec outputs that fired.
  std::vector<std::string> fired;
  // A State Machine's, oldest first: the latest ones of a long run.
  std::vector<PhGraphRunTransition> transitions;
};

// Keeps what the nodes of a run did, as they do it. Written on the run's
// thread, read on any.
class PH_API PhGraphRunRecord {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Clock = std::chrono::steady_clock;

  PhGraphRunRecord();
  ~PhGraphRunRecord();

  // What the file calls each node of the run's instance, by the instance's id.
  // A node it does not know is not recorded: it is of another graph.
  void know(std::unordered_map<std::string, std::string> files);
  // The event: what ran before it only worked out its values.
  void begin();
  void ran(const PhGraphNode &node, Clock::time_point began,
           Clock::time_point ended);
  // A node that does not run again, giving what it gave in the run this one
  // is run from: written down with no runs.
  void kept(const PhGraphNode &node);
  // `machine`, a State Machine, starts the state `to`.
  void moved(const PhGraphNode &machine, std::string from, std::string to,
             std::string via);
  // The run ends at `node`, whose failure nothing takes up.
  void failed(const PhGraphNode &node, const std::string &error);
  // Takes in what the run of one item did, whose file is this one's instance.
  // Of many items the first ones are kept, and the first that failed.
  void absorb(size_t item, const PhGraphRunRecord &of, bool hasFailed);

  std::vector<PhGraphRunStep> steps() const;
};

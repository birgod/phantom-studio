#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"

#include <functional>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <unordered_map>

class PhGraphRun;
class PhGraphRunRecord;

// What the nodes of a run gave as it ended, by node as the graph's file names
// it and by output: the data, whole, that a run from one of its nodes starts
// from. What only means something in the run it was made in (an agent's link
// to its tools) is not kept.
using PhGraphRunValues =
    std::unordered_map<std::string, std::map<std::string, PhVariant>>;

// What to run, and what with.
struct PhGraphRunRequest {
  std::shared_ptr<const PhGraphDefinition> definition;
  // The node whose event this is, by its id in the definition; empty for the
  // Graph Input: a call.
  std::string trigger;
  PhVariant input;
  std::stop_token stop;
  // Its id among the server's runs, for what it calls to say who called.
  std::string id;
  // The run it is called from.
  std::shared_ptr<PhGraphRun> outer;
  // Takes down what the nodes do, of one that runs per event.
  std::shared_ptr<PhGraphRunRecord> record;
  std::shared_ptr<PhGraphRunHandoff> handoff;
  // A Task, as it goes: a few times a second, on this thread.
  std::function<void(const PhGraphRunInfo &)> progress;
  // Runs from this node, by its id in the definition, rather than from the
  // trigger: the others give what they gave in the run `resume` is of, and
  // the node runs as a pulse to its first exec input would run it.
  std::string from;
  std::shared_ptr<const PhGraphRunValues> resume;
  // Filled with what its nodes gave as it ends; of a run per event only.
  std::shared_ptr<PhGraphRunValues> values;
};

// Runs an instance of the graph to its end on this thread, sleeping while its
// nodes wait for something; a Task is stepped as a scene would be, and asked
// to stop it cleans up first. Fills the state, the output, the error and the
// time of what it returns.
PH_API PhGraphRunInfo phRunGraph(const PhGraphRunRequest &request);

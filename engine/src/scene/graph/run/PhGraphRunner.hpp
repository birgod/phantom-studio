#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"

#include <functional>
#include <memory>
#include <stop_token>
#include <string>

class PhGraphRun;
class PhGraphRunRecord;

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
};

// Runs an instance of the graph to its end on this thread, sleeping while its
// nodes wait for something; a Task is stepped as a scene would be, and asked
// to stop it cleans up first. Fills the state, the output, the error and the
// time of what it returns.
PH_API PhGraphRunInfo phRunGraph(const PhGraphRunRequest &request);

#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>

class PhGraphNode;
class PhGraphRunHandoff;
class PhGraphRunRecord;

// One run of a graph, from its start to its end (a Graph's, a OneShot Graph
// Scene's for an event, a started part's): what its nodes and whoever steps it
// share. A graph that just plays has none.
class PH_API PhGraphRun {
public:
  // The run this one is in: of the graph that called it, or has it as a part.
  std::shared_ptr<PhGraphRun> outer;
  // As PhGraphRunServer has it; empty for one that is not among its runs.
  std::string id;
  // How far in this one is.
  int depth() const;
  // The id to look it up by: its own, or the nearest outer run's (a started
  // part runs in one of its own). Empty when none is kept.
  const std::string &keptId() const;
  // Set when the run is to end.
  std::stop_token stop;
  // What its nodes did; null when nobody is to look.
  std::shared_ptr<PhGraphRunRecord> record;
  // From the trigger that started it, for that trigger's node in here.
  std::shared_ptr<PhGraphRunHandoff> handoff;

  // What the run gives back: a Graph Output's values by name. A later one
  // replaces an earlier one's of the same name. Graph thread, like all but
  // wake().
  void give(const std::map<std::string, PhVariant> &values);
  bool hasOutput() const { return _given; }
  const std::map<std::string, PhVariant> &output() const { return _output; }

  // The run ends here: `node` failed and nothing in the graph takes it up.
  // The first one counts.
  void fail(const PhGraphNode &node, std::string message);
  bool failed() const { return !_failedNode.empty(); }
  const std::string &failedNode() const { return _failedNode; }
  const std::string &failedNodeName() const { return _failedNodeName; }
  const std::string &failure() const { return _failure; }
  // Forgets the failure, for what is left to do to go on.
  void clearFailure();

  // A node's work finished: step now, this one and those it is in. Any
  // thread.
  void wake();
  // Until wake(), the stop, or `most`. True when woken.
  bool waitForWork(std::chrono::milliseconds most);

private:
  bool _given = false;
  std::map<std::string, PhVariant> _output;
  std::string _failedNode;
  std::string _failedNodeName;
  std::string _failure;
  std::mutex _mutex;
  std::condition_variable_any _woken;
  bool _wake = false;
};

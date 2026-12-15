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

// One event's run of a graph (PhGraphExecution::PerEvent): what the instance
// made for it, its nodes and whoever steps it share. A graph that is open and
// playing has none.
class PH_API PhGraphRun {
public:
  // A run inside a run, and so on: how far in this one is.
  int depth = 0;
  // Set when the run is to end.
  std::stop_token stop;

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

  // A node's work finished: step now. Any thread.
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

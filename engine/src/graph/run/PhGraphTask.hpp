#pragma once

#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhGraphContainer;
class PhGraphExecutor;
class PhGraphInputNode;
class PhGraphRun;

// A graph whose execution is Task, from its start to its end. Whoever has the
// nodes starts, steps and stops them; this one says when it is over.
//
// It is over at a Graph Output's "finish". One ended before that -- cancelled,
// out of time, a failure nothing takes up, the graph it is in stopping -- is
// left to clean up: the Tasks in it end first, then the Graph Input fires
// "stopping", and what that leads to runs to its finish or until it is quiet,
// for the Graph Input's stopTimeout at most. What was under way goes no
// further meanwhile.
class PH_API PhGraphTask {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphTask(PhGraphContainer &contents, PhGraphExecutor &executor);
  ~PhGraphTask();

  bool isGoing() const;
  bool isStopping() const;
  // Null while it is not going.
  const std::shared_ptr<PhGraphRun> &run() const;

  // Why it cannot start, empty when it did: what it needs to itself is taken,
  // or it has no Graph Input. `name` is what people call it. Its run is `run`
  // when given (a run of the Graph itself), else one of its own in `outer`.
  std::string begin(PhGraphInputNode *input, const PhVariant &values,
                    const std::string &name, std::shared_ptr<PhGraphRun> outer,
                    std::shared_ptr<PhGraphRun> run = {});
  // Ends it as `state`, once it has cleaned up. The first one counts.
  void stop(PhGraphRunState state, const std::string &why = {});
  // After each step of its nodes: whether it is over with that one.
  bool settle(double deltaTime);

  // An object of its Graph Outputs' values: its result once it finished, and
  // what is on their pins until then.
  PhVariant outputs() const;
  // How it goes, or went.
  const PhGraphRunInfo &info() const;
};

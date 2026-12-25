#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// What the graph gives: a pin per line of `results` (PhGraphParameter). Of a
// run, the values there when "finish" fires are its result, and there may be
// several, one at the end of each branch.
class PH_API PhGraphOutputNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphOutputNode();
  ~PhGraphOutputNode() override;

  const std::vector<std::string> &results() const;
  void setResults(const std::vector<std::string> &results);

  void setGraph(PhGraph *graph) override;
  void process() override;

private:
  void syncPins();
};

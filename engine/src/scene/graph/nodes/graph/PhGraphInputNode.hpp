#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

// What the graph takes. `inputs` declares it, a line each (PhGraphParameter),
// and each comes out on a pin of that name; "input" is all of it as one value.
// In a graph that runs per event it is where a call comes in, and "started"
// fires once.
class PH_API PhGraphInputNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphInputNode();
  ~PhGraphInputNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);
  const std::vector<std::string> &inputs() const;
  void setInputs(const std::vector<std::string> &inputs);
  double timeout() const;
  void setTimeout(double seconds);
  const std::string &sample() const;
  void setSample(const std::string &json);

  // Pressed in the open graph, it runs it with `sample`.
  bool startsRun() const override { return true; }
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;

private:
  void give(const PhVariant &input);
  void giveDefaults();
};

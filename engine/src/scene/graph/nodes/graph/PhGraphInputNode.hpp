#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

// What starting a Task that is going on does.
enum class PhGraphWhenRunning {
  Ignore,
  // Ended as a cancel does, clean-up and all, it starts again.
  Restart,
};

// What the graph takes. `inputs` declares it, a line each (PhGraphParameter),
// and each comes out on a pin of that name; "input" is all of it as one value.
// In a graph that runs per event, or a Task, it is where a run starts:
// "started" fires once. "stopping" is a Task's, ended before it finished: what
// is wired there puts things in order (PhGraphTask).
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
  double stopTimeout() const;
  void setStopTimeout(double seconds);
  PhGraphWhenRunning whenRunning() const;
  void setWhenRunning(PhGraphWhenRunning when);
  // What a Task has to itself while it goes on (PhGraphClaims): assets, or the
  // inputs that name them.
  const std::vector<std::string> &exclusive() const;
  void setExclusive(const std::vector<std::string> &assets);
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

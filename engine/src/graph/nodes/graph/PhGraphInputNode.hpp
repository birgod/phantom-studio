#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// What starting a run that is going on does.
enum class PhGraphWhenRunning {
  Ignore,
  // Ended as a cancel does, clean-up and all, it starts again.
  Restart,
};

// What the graph takes. `parameters` declares it, a line each
// (PhGraphParameter), and each comes out on a pin of that name; "input" is all
// of it as one value. In a Graph, or a OneShot Graph Scene, it is where a run
// starts: "started" fires once. "stopping" fires when a run is ended before it
// finished: what is wired there puts things in order (PhGraphSession). A graph
// that is made into a shader has none of these three.
class PH_API PhGraphInputNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphInputNode();
  ~PhGraphInputNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);
  const std::vector<std::string> &parameters() const;
  void setParameters(const std::vector<std::string> &parameters);
  double timeout() const;
  void setTimeout(double seconds);
  double stopTimeout() const;
  void setStopTimeout(double seconds);
  PhGraphWhenRunning whenRunning() const;
  void setWhenRunning(PhGraphWhenRunning when);
  // What a run has to itself while it goes on (PhGraphClaims): assets, or the
  // inputs that name them.
  const std::vector<std::string> &exclusive() const;
  void setExclusive(const std::vector<std::string> &assets);
  const std::string &sample() const;
  void setSample(const std::string &json);

  void setGraph(PhGraph *graph) override;
  // Pressed in the open graph, it runs it with `sample`.
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;

private:
  void syncPins();
  void give(const PhVariant &input);
  void giveDefaults();
};

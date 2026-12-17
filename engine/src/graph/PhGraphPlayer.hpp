#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhSignal.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>

// A Graph of the project in something that is not a graph: what the Graph
// components of the 3D, 2D and Composite scenes are (PhGraphHost). It is a
// graph of one node, that Graph, so it runs there as it does in another graph:
// a started one cleans up, has its devices to itself, and is what its model
// is.
//
// On the thread of the scene it is in, like everything in one.
class PH_API PhGraphPlayer {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphPlayer();
  ~PhGraphPlayer();

  // By its asset's id, or its path.
  const std::string &graph() const;
  void setGraph(const std::string &graph);
  // As a Graph node plays it (PhGraphReferenceNode::mode).
  PhGraphPartMode mode() const;
  void setMode(PhGraphPartMode mode);

  // What it is given: an object by its inputs' names. One left out has the
  // graph's own default.
  const PhVariant &inputs() const;
  void setInputs(const PhVariant &inputs);
  void setInput(const std::string &name, const PhVariant &value);
  // The project's graphs, for a property that names one.
  static std::string choices();
  // What it takes, for whoever gives it (phDescribeParameters).
  PhVariant parameters() const;
  // The node an input of type "node" is when nothing else is given: the one
  // the component is on.
  void setSelf(const std::string &nodeId);

  // An object of its outputs' values, and one of them.
  PhVariant outputs() const;
  PhVariant output(const std::string &name) const;

  // While the scene plays. One that plays Always runs from here until
  // cancel(); a started one to its end.
  void start();
  // A started one is over once it has cleaned up.
  void cancel();
  // Fires an input that is a pulse.
  void pulse(const std::string &input);
  bool isRunning() const;
  // Why it failed, until it is started again.
  std::string error() const;
  // Whether the graph is there, and whole.
  PhDiagnostic status() const;
  // One that has an end came to it.
  PhSignal<PhGraphRunInfo> &finished();

  // --- What the scene it is in does -----------------------------------------
  void load();
  void unload();
  // With `starts` it starts with the scene, as start() would.
  void play(bool starts);
  // Returns once a started one has cleaned up.
  void stop();
  void step(double deltaTime);
  // Takes up a change to the graph's file.
  void refresh();
};

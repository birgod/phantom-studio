#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhStartableNode.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// A graph written in place: what is in it is its own, edited and saved with
// it. Its pins are what the Graph Input and Outputs in it declare, as a
// Graph's are; a Graph of the project is a Graph node (PhGraphPartNode).
//
// How it plays what is in it is its mode, as a Graph node's. Always: spliced
// into the graph around it, stepped with the rest. Started: "start" begins it
// from its Graph Input, it steps until a Graph Output's "finish", and "cancel"
// lets it clean up first. The nodes are the same from one start to the next:
// what their pins had stays to be looked at.
class PH_API PhGroupNode : public PhStartableNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGroupNode();
  explicit PhGroupNode(const std::string &name);
  ~PhGroupNode() override;

  PhGraphMode mode() const;
  // Not while it goes on. The pins one mode has and the other has not stay
  // while they are wired.
  void setMode(PhGraphMode mode);
  // Why it could not run as it is.
  PhDiagnostic status() const;

  const PhGraphSignature &signature() const override { return ownSignature(); }
  bool runsApart() const override;
  void process() override;
  // In a graph that is made into a shader it is what is in it, Always.
  void setGraph(PhGraph *graph) override;
  // Read back, its pins are the file's: the declarations only tie them inside.
  void rebindInterface() override;
  // Out of what it is being read from, a Graph Input says nothing yet.
  void contentsDeclared() override;

protected:
  bool playsDriven() const override { return !runsApart(); }
  std::vector<std::string_view> runInputs() const override;
  std::vector<std::string_view> runOutputs() const override;
};

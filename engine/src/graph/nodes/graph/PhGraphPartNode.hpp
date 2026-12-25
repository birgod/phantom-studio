#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhStartableNode.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct PhGraphDefinition;
struct PhGraphParameter;

// A Graph of the project, used as one node. Its pins are what the Graph's
// Graph Input and Outputs declare, and its contents are made from the Graph's
// model: they are not this graph's, are not saved with it, and are made again
// when the model changes. Many nodes may be one Graph, each with values of its
// own. What is written in place is a Group (PhGroupNode).
//
// In a graph that is made into a shader it is a shader function of the project
// (PhShaderFunctionResource), and what is in that is written in its place
// (phInlineParts).
//
// How it plays the Graph is its mode. Started: "start" begins it, it steps
// with this graph in nodes it has to itself until its Graph Output finishes
// (PhGraphSession), and "cancel" ends it; every start begins with fresh nodes,
// and those of the last one stay to be looked at. Always: spliced in as a
// group's contents are, it steps with the rest.
class PH_API PhGraphPartNode : public PhStartableNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphPartNode();
  ~PhGraphPartNode() override;

  // The graph, by its asset's id or its path.
  const std::string &asset() const;
  void setAsset(const std::string &graph);
  PhGraphMode mode() const;
  void setMode(PhGraphMode mode);
  std::string graphOptions() const;
  // The graph as this node has it; null before it is in one.
  const std::shared_ptr<const PhGraphDefinition> &definition() const;
  // What its graph says of an input; null for a pin it does not declare.
  const PhGraphParameter *input(const std::string &name) const;
  // How often an output that is a pulse has fired, for whoever has no wire on
  // it: a wire is led past the pin itself.
  uint64_t pulses(const std::string &output) const;
  // Gives it the pins of its graph, which otherwise come as it is put in one.
  void readPins();

  // Why it is not there, or not whole.
  PhDiagnostic status() const;
  // What the Graph's model calls the node `own` of its contents; empty for
  // one the model has no node of.
  std::string modelIdOf(const std::string &own) const;

  // Makes the contents again when the graph, or one it has as a part, was read
  // again since; returns whether it did.
  bool refresh();
  // Lets go of the pins the graph no longer has and nothing is wired to. Once
  // the wires are there: with them still to come, every pin looks unwired.
  void dropAbsentPins();

  const PhGraphSignature &signature() const override;

  void setGraph(PhGraph *graph) override;
  bool ownsContents() const override { return false; }
  bool runsApart() const override;
  void process() override;

protected:
  bool playsDriven() const override { return !runsApart(); }
  void renew() override;
  std::string whyNotStart() const override;
  void ended() override;

private:
  void build();
  void makeContents();
  void syncPins(PhAbsentPin absent);
  bool isInsideItself(const std::string &assetId) const;
};

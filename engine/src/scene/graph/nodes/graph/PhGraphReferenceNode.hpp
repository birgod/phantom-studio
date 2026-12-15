#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <memory>
#include <string>

struct PhGraphParameter;

// Another graph of the project, used as one node. Its pins are what that
// graph's Graph Input and Outputs declare, and its contents are made from the
// file: they are not this graph's, are not saved with it, and are made again
// when the file changes. Many nodes may be one graph, each with values of its
// own.
//
// A Continuous graph is spliced in as a group's contents are, and steps with
// the rest. One that runs per event is called: "start" runs it once
// (PhGraphRunServer), and "done" or "failed", with "error", tells how it
// ended.
class PH_API PhGraphReferenceNode : public PhGroupNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphReferenceNode();
  ~PhGraphReferenceNode() override;

  // The graph, by its asset's id or its path.
  const std::string &asset() const;
  void setAsset(const std::string &graph);
  std::string graphChoices() const;
  // What its graph says of an input; null for a pin it does not declare.
  const PhGraphParameter *input(const std::string &name) const;
  // Gives it the pins of its graph, which otherwise come as it is put in one.
  void readPins();

  // Why it is not there, or not whole.
  PhDiagnostic status() const;

  // Makes the contents again when the graph, or one it has as a part, was read
  // again since; returns whether it did.
  bool refresh();
  // Lets go of the pins the graph no longer has and nothing is wired to. Once
  // the wires are there: with them still to come, every pin looks unwired.
  void dropAbsentPins();

  void setGraph(PhGraphScene *graph) override;
  PhVariant slotFallback(const PhGraphInterfaceSlot &slot) const override;
  bool ownsContents() const override { return false; }

private:
  void build();
  bool keepsItsCall();
  void syncPins(PhAbsentPin absent);
  bool isInsideItself(const std::string &assetId) const;
};

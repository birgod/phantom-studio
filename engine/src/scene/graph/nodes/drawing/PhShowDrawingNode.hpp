#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Puts a drawing on a Drawing layer (PhDrawingLayerComponent) of any scene that
// runs: in place of the one before, or over it. The layer is empty again once
// the graph stops.
class PH_API PhShowDrawingNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhShowDrawingNode();
  ~PhShowDrawingNode() override;

  // The component, or the layer it is on.
  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  // Each drawing is over all the ones before, until `clear`.
  bool keep() const;
  void setKeep(bool keep);

  void process() override;
  void onStart() override;
  void onStop() override;
};

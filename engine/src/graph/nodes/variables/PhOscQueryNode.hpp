#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhOscQueryResource;

// Serves an OSC Query asset to other programs while the graph plays, and says
// how many are connected. What they set are variables: nothing has to be wired
// here for it.
class PH_API PhOscQueryNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOscQueryNode();
  ~PhOscQueryNode() override;

  PhRef<PhOscQueryResource> server() const;
  void setServer(PhRef<PhOscQueryResource> server);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;
};
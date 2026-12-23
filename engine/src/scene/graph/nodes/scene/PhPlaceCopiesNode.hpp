#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshCopySettings.hpp"

#include <memory>
#include <string>

// Says where the copies of a Mesh Copies component are, how they are turned,
// how large, in what colour and which are shown: a number for each on the
// wires, as channels, arrays or tensors. Of a list with fewer than there are
// copies the first follows the last.
//
// The component belongs to its scene's thread, so what it is given arrives
// there with the next step. It keeps it until the graph or its scene stops.
class PH_API PhPlaceCopiesNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPlaceCopiesNode();
  ~PhPlaceCopiesNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};

#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhResource;

// Source node: names an asset. Emits its id, which is how a reference travels
// -- Set Property turns the id back into the asset when it writes it into a
// reference (a player's source, a material's texture), exactly as a scene file
// or an MCP call does.
class PH_API PhAssetNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAssetNode();
  ~PhAssetNode() override;

  PhSharedRef<PhResource> asset() const;
  void setAsset(PhSharedRef<PhResource> asset);

  void process() override;
};

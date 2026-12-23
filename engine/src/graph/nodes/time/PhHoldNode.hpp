#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Keeps a value of any type as it was at the last `sample`: another place for a
// lamp at each beat, the score as the game ended. While `follow` holds it gives
// the value as it is, and keeps the last there was when that ends.
//
// It begins with the first value there is. `sampled` fires once the new one is
// on the output.
class PH_API PhHoldNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhHoldNode();
  ~PhHoldNode() override;

  void process() override;

protected:
  void onStart() override;
};

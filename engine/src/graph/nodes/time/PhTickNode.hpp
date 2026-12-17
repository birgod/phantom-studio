#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PH_API PhTickNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTickNode();
  ~PhTickNode() override;

  uint64_t tickCount() const;

  void process() override;

protected:
  void onStart() override;
};

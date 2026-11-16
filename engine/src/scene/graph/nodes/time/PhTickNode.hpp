#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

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

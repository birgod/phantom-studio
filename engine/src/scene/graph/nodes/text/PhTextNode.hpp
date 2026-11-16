#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Source node: emits a constant text on its single output port. What Value is
// for numbers -- the other side of a comparison, a message to send, an id.
class PH_API PhTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextNode();
  ~PhTextNode() override;

  const std::string &text() const;
  void setText(const std::string &text);

  void process() override;
};

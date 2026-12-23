#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <string>

// Words on the canvas, for whoever opens the graph next: it has no pins and
// does nothing. The editor shows the text where another node has its pins.
class PH_API PhCommentNode : public PhGraphNode {
private:
  std::string _text;

public:
  PhCommentNode();

  const std::string &text() const { return _text; }
  void setText(const std::string &text);
};

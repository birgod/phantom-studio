#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Convert node: parses a textual date/time into a PhDateTime. The "text"
// property holds an editable, serialized default; a connected "text" input
// overrides it at runtime. Emits the parsed value as a PhDateTime ("datetime")
// and as a Unix timestamp ("unix").
class PH_API PhDateTimeFromTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDateTimeFromTextNode();
  ~PhDateTimeFromTextNode() override;

  const std::string &text() const;
  void setText(const std::string &text);

  void process() override;
};

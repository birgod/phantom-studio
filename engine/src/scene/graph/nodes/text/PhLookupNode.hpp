#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <map>
#include <memory>
#include <string>

// Flow node: looks `key` up in a table and says what it found.
//
// The table is text to text, edited as named rows in the property panel. Text
// is what every source of keys already speaks -- a tag's UID, a serial line, a
// network message -- and what a value becomes when it is written into a
// property is that property's business (a number, an enum's name, an asset's
// id), so one table serves all of them.
//
// Runs when `in` fires rather than when `key` changes: the same card tapped
// twice is two events, and the second has to be answered too.
class PH_API PhLookupNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLookupNode();
  ~PhLookupNode() override;

  std::map<std::string, std::string> table() const;
  void setTable(const std::map<std::string, std::string> &table);

  // What `value` carries when the key is not in the table.
  const std::string &fallback() const;
  void setFallback(const std::string &fallback);

  void process() override;
};

#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// One value out of a json value (or JSON text), by a path: "rows[0].zone",
// "choices[0].message.content" (phValueAt). A list or an object comes out as
// itself; null as an empty value that was found.
class PH_API PhJsonGetNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJsonGetNode();
  ~PhJsonGetNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);

  void process() override;
};

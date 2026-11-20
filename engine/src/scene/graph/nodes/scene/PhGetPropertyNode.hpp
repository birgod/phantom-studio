#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include "reflection/PhVariant.hpp"

#include <memory>
#include <optional>
#include <string>

// What `property` of the object `targetId` names holds: an object of this
// node's graph, or of any open scene -- as that scene last published it, when
// it runs on its own thread. With `componentType`, a node named stands for its
// component of that type.
PH_API std::optional<PhVariant>
phReadSceneProperty(PhGraphNode &node, const std::string &targetId,
                    const std::string &property,
                    const std::string &componentType = {});

// Source node: reads a reflected property from a graph-local or registered
// scene object onto its output port.
class PH_API PhGetPropertyNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGetPropertyNode();
  ~PhGetPropertyNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  const std::string &property() const;
  void setProperty(const std::string &name);

  void process() override;
};

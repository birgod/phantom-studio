#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Fails on purpose: what came is not what the graph can go on with. Nothing
// wired to "failed", the run, the Task or the item it is in fails with its
// message.
class PH_API PhFailNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFailNode();
  ~PhFailNode() override;

  const std::string &message() const;
  void setMessage(const std::string &message);

  void process() override;
  std::string failureMessage() const override;
};

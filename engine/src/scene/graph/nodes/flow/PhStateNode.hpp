#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphTaskNode.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// A Task written where it is used: what is in it is its own, edited and saved
// with it, and runs as a Task graph's contents do -- "start" begins them from
// the Graph Input in it, they step until a Graph Output's "finish", and
// "cancel" lets them clean up first. Its pins are what that Graph Input and
// Outputs declare. One grown worth using elsewhere is made a graph of its own
// with Extract as Graph.
//
// The nodes are the same from one start to the next: they are started and
// stopped again, and what their pins had stays to be looked at.
class PH_API PhStateNode : public PhGraphTaskNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStateNode();
  ~PhStateNode() override;

  // Why it could not run as it is.
  PhDiagnostic status() const;

  const PhGraphSignature &signature() const override;
  bool runsApart() const override { return true; }
  void process() override;
  void rebindInterface() override;
  void contentsDeclared() override;

protected:
  explicit PhStateNode(const std::string &name);
  // The pins a Task has, beside those it declares.
  virtual std::vector<std::string_view> runOutputs() const;
  void declare(PhAbsentPin absent);
};

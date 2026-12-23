#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhVariablesResource;

// A variable of a Variables asset, as it is now: whoever set it, in whatever
// scene.
class PH_API PhGetVariableNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGetVariableNode();
  ~PhGetVariableNode() override;

  PhRef<PhVariablesResource> variables() const;
  void setVariables(PhRef<PhVariablesResource> variables);
  const std::string &variable() const;
  void setVariable(const std::string &name);
  // The asset's variables, for `variable` to choose from.
  std::string variableOptions() const;

  // Whether it has one to read.
  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;

private:
  void follow();
};

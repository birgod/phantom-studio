#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// A formula (PhExpression): "a * 2 + sin(time)". Every name in it is an input,
// which is there because the formula names it, but for the ones the node knows
// itself: `time`, the seconds since the graph started, `deltaTime`, the seconds
// since the step before, and `frame`, how many steps there have been.
//
// While it cannot be read, half typed, the inputs stay as they were and the
// output keeps the last value; so does it when what arrives cannot be worked
// with. `status` says why.
class PH_API PhExpressionNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhExpressionNode();
  ~PhExpressionNode() override;

  const std::string &expression() const;
  void setExpression(const std::string &expression);

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  void syncPins();
  // The input a name of the formula has, not a pin that drives a property.
  PhGraphPort *pinNamed(const std::string &name) const;
};

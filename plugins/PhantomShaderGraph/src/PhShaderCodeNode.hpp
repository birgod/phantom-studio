#pragma once

#include <graph/PhGraphPort.hpp>
#include "PhShaderNode.hpp"

#include <map>
#include <memory>
#include <string>

// HLSL written by hand (PhShaderCode): what its main() takes are the node's
// inputs, and what it gives the outputs.
//
// The pins are the code's: one that is no longer in it goes, and comes back
// with its wires when the code has it again, as after an undo.
class PhShaderCodeNode : public PhShaderNode {
public:
  PhShaderCodeNode();
  void write(PhShaderWriter &out) const override;

  const std::string &code() const { return _code; }
  void setCode(const std::string &code);

private:
  void syncPins();

  std::string _code;
  // Still those of the code every new node has.
  bool _firstPins = true;
  // The pins there were, by direction, name and type.
  std::map<std::string, std::shared_ptr<PhGraphPort>> _former;
};

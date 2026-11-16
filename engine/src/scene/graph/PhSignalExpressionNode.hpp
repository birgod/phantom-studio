#pragma once

#include "audio/dsp/PhAudioExpression.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

/**
 * @brief One per-sample operation, drawn as a node
 *
 * The operators a folded patch is built out of. They exist only inside a
 * signal group, the same way a gen~ operator exists only inside gen~, and for
 * the same reason: a chain runs whole blocks, so an operator on its own would
 * have to become a processor of its own, and a graph of those cannot express
 * either a two-signal operand or a value that travels backwards in time.
 *
 * Folded, both are ordinary. Two operands are two registers, and last sample
 * is a register that was kept.
 */
class PH_API PhSignalExpressionNode : public PhSignalGraphNode {
public:
  PhSignalExpressionNode() = default;

  // What this node computes, and how many operands it takes.
  virtual PhAudioOp expressionOp() const = 0;
  virtual int operandCount() const { return 2; }
  virtual float immediate() const { return 0.0f; }

  // Nothing on its own. The compiler passes its input along, so a patch built
  // outside a group is quiet rather than broken -- and the group is where the
  // node is meant to be.
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return nullptr;
  }
};

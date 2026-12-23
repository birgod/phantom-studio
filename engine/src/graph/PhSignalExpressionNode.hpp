#pragma once

#include "audio/dsp/PhAudioExpression.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <memory>

class PhAudioTable;

/**
 * @brief One per-sample operation, drawn as a node
 *
 * The operators a folded patch is built out of. In a signal group they are
 * instructions of the one program the group becomes, which is what lets a value
 * travel backwards in time: last sample is a register that was kept.
 *
 * Outside one, each is a program of its own and a step of the chain, working
 * on whole blocks. What it computes is the same; what it cannot do there is be
 * part of a loop.
 */
class PH_API PhSignalExpressionNode : public PhSignalGraphNode {
public:
  PhSignalExpressionNode() = default;

  // What this node computes, and how many operands it takes.
  virtual PhAudioOp expressionOp() const = 0;
  virtual int operandCount() const { return 2; }
  virtual float immediate() const { return 0.0f; }
  // How long a delay is.
  virtual int delaySamples() const { return 1; }
  // A number that is set while the program runs. It is added to the first
  // operand.
  virtual std::shared_ptr<const std::atomic<float>> liveValue() const {
    return nullptr;
  }
  // The rows it reads or writes, of an operation that does.
  virtual std::shared_ptr<PhAudioTable> rows() const { return nullptr; }
  // What an operand is with nothing wired to it.
  virtual float unwired(int /*operand*/) const { return 0.0f; }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  // As wide as the widest operand.
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
};

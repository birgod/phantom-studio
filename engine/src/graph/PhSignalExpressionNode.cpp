#include "graph/PhSignalExpressionNode.hpp"

#include "graph/PhSignalExpressionCompiler.hpp"

#include <algorithm>

std::unique_ptr<PhAudioProcessor>
PhSignalExpressionNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PhAudioExpressionProcessor>(
      phSignalOperatorProgram(*this));
}

int PhSignalExpressionNode::outputPortChannels(int, std::span<const int> inputs,
                                               int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

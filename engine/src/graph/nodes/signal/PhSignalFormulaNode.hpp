#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// The Expression node for sound: a formula (PhExpression) worked out for every
// sample. Every name in it is a signal input, but for the ones the node knows
// itself: `last`, what it gave a sample ago, which is all a filter needs;
// `time`, the seconds it has been running, and `sampleRate`.
//
// While it cannot be read, half typed, it goes on with the last one that could.
// `status` says why.
class PH_API PhSignalFormulaNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalFormulaNode();
  ~PhSignalFormulaNode() override;

  const std::string &expression() const;
  void setExpression(const std::string &expression);

  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;

private:
  void syncPins();
};

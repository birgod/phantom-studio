#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhTableResource;

// The Expression node for sound: a formula (PhExpression) worked out for every
// sample. Every name in it is a signal input, but for the ones the node knows
// itself: `last`, what it gave a sample ago, which is all a filter needs;
// `time`, the seconds it has been running, and `sampleRate`.
//
// read(row), write(row, value) and add(row, value) work with rows of numbers,
// `rows` of them: a column of a Table, which every node that has it hears at
// once, or with no table a memory of the node's own, one for each channel. So a
// delay line is write(time * sampleRate, in); read(time * sampleRate - 1000).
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

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;
  // How many the memory of its own has, which is there with no table.
  static constexpr int kMostRows = 1'000'000;
  int rows() const;
  void setRows(int rows);
  // The last row is followed by the first; off, there is nothing beyond.
  bool wrap() const;
  void setWrap(bool wrap);

  PhDiagnostic status() const;

  void process() override;

  // One that writes to a Table has done something, heard or not.
  bool isListener() const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void syncPins();
  void report();
};

#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhTableResource;

// A column of a Table read as a sound is: where, says the signal at `at`, from
// 0 to 1 over all its rows. Under a Phasor it is a waveform; under an envelope
// or another sound, the shape that one is given.
//
// What is written to the table is heard at once, without a new chain.
class PH_API PhSignalTableNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalTableNode();
  ~PhSignalTableNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;

  // The last row is followed by the first; off, it ends there.
  bool wrap() const { return setting(0) != 0.0f; }
  void setWrap(bool wrap) {
    setSetting(0, wrap ? 1.0f : 0.0f, 0.0f, 1.0f, "wrap");
  }
  // A curve through the rows rather than steps from one to the next.
  bool smooth() const { return setting(1) != 0.0f; }
  void setSmooth(bool smooth) {
    setSetting(1, smooth ? 1.0f : 0.0f, 0.0f, 1.0f, "smooth");
  }

  // Whether it has a column to read.
  PhDiagnostic status() const;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;

protected:
  void onStart() override;

private:
  void readTable();
};

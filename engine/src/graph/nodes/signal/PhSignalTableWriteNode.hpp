#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhTableResource;

// What a row keeps of the samples that fall on it.
enum class PhTableKeep {
  Last,
  Mean,
  Loudest, // the one furthest from 0, on whichever side
};

// Sound written to a column of a Table, for whatever reads tables: a waveform
// for Table Signal, a curve to look at, numbers for a graph.
//
// From `start` it goes through the rows once, as long as `duration` says, or
// round and round. With something wired to `at` that says where instead, from 0
// to 1 over all the rows, until `stop`: a Phasor in step with the sound writes
// one turn of it.
//
// The table has it a frame of the picture later. It is only this run's, as all
// that is written to a Table is.
class PH_API PhSignalTableWriteNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalTableWriteNode();
  ~PhSignalTableWriteNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const;
  void setColumn(const std::string &column);
  std::string columnOptions() const;
  // The table is given those it lacks of so many; 0 takes it as it is.
  int rows() const;
  void setRows(int rows);

  float duration() const { return setting(0); }
  void setDuration(float seconds) {
    setSetting(0, seconds, 0.0001f, 3600.0f, "duration");
  }
  bool loop() const { return setting(1) != 0.0f; }
  void setLoop(bool loop) {
    setSetting(1, loop ? 1.0f : 0.0f, 0.0f, 1.0f, "loop");
  }
  PhTableKeep keep() const {
    return static_cast<PhTableKeep>(static_cast<int>(setting(2)));
  }
  void setKeep(PhTableKeep keep) {
    setSetting(2, static_cast<float>(keep), 0.0f, 2.0f, "keep");
  }
  // Rows that are stepped over get what lies between, as under a pen.
  bool fill() const { return setting(3) != 0.0f; }
  void setFill(bool fill) {
    setSetting(3, fill ? 1.0f : 0.0f, 0.0f, 1.0f, "fill");
  }
  bool writeOnStart() const;
  void setWriteOnStart(bool write);

  // Whether it has a column to write to.
  PhDiagnostic status() const;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void findRows();
};

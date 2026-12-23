#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhAudioTable;
class PhTableResource;

/**
 * @brief The column of a Table a signal node works with
 *
 * All that work with the same column have the same numbers (PhAudioTable), so
 * what one writes the others hear at once. sync(), which each calls every
 * frame, brings what sound wrote to the Table, and what else changed there to
 * the sound.
 *
 * All of it is for the thread the node runs on; a processor has numbers().
 */
class PH_API PhSignalTable {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalTable();
  ~PhSignalTable();

  PhRef<PhTableResource> table() const;
  const std::string &column() const;
  // Whether that is another one.
  bool setTable(PhRef<PhTableResource> table);
  bool setColumn(const std::string &column);
  std::string columnOptions() const;

  void sync();
  // The scene stops: what is not in the Table yet was only this run's.
  void release();

  // Null with none to work with; status() says why.
  const std::shared_ptr<PhAudioTable> &numbers() const;
  // Which they are, for processorSignature(); 0 for none.
  uint64_t signature() const;
  const PhDiagnostic &status() const;
};

#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

/**
 * @brief What a Scene Flow leaves on the disk as it plays
 *
 * Under local://scene-flows, in a folder for each project: a table of which
 * state was on when and for how long, one for each month, as a spreadsheet
 * reads it; and the state that was on last, to begin with again after the
 * machine went down.
 *
 * Written on a thread of its own: a disk that takes its time holds up no frame.
 * Any thread may call any of it.
 */
class PH_API PhSceneFlowJournal {
public:
  // One row of the table.
  struct Line {
    std::string event; // entered, failed, started, stopped
    std::string state;
    std::string before;   // the state that was on until then
    double seconds = 0.0; // for how long it had been
    std::string message;
  };
  struct Kept {
    std::string stateId;
    // How often the flow was begun with it again without it having lasted.
    int resumed = 0;
    // The flow was stopped, and did not just go.
    bool isEnded = false;
  };

  PhSceneFlowJournal();
  // Writes what there is left to.
  ~PhSceneFlowJournal();
  PhSceneFlowJournal(const PhSceneFlowJournal &) = delete;
  PhSceneFlowJournal &operator=(const PhSceneFlowJournal &) = delete;

  // `flow`: what it is called.
  void write(const std::string &flow, Line line);
  // `asset`: the id of its asset.
  void keep(const std::string &asset, Kept kept);
  // As it was kept last, by whichever run of the project.
  std::optional<Kept> kept(const std::string &asset);
  // Waits until all of it is on the disk.
  void flush();

  // Of the project that is open.
  static std::filesystem::path folder();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

class PhAudioEventLog;

// What a control on a panel is at, for whoever is on another thread: the graph
// of another scene, which looks once a step and has to hear of a tap that
// began and ended between two looks.
class PH_API PhControlState {
public:
  struct Reading {
    PhVariant value;
    // Each only ever rises.
    uint64_t changes = 0;
    uint64_t presses = 0;
    uint64_t releases = 0;
    bool held = false;
  };
  Reading reading() const;
  // The notes a keyboard plays; null for any other control.
  std::shared_ptr<const PhAudioEventLog> notes() const;

  void setValue(const PhVariant &value);
  // What it is at without having been moved: no change to anybody.
  void begin(const PhVariant &value);
  void press();
  void release();
  void setNotes(std::shared_ptr<const PhAudioEventLog> notes);

private:
  mutable std::mutex _mutex;
  Reading _reading;
  std::shared_ptr<const PhAudioEventLog> _notes;
};

// The controls there are, by the ids of their components, and by those of the
// layers they are on.
class PH_API PhControlBoard {
public:
  // Known for as long as the control holds on to its state.
  static void post(const std::string &id,
                   const std::shared_ptr<PhControlState> &state);
  static std::shared_ptr<const PhControlState> find(const std::string &id);
};

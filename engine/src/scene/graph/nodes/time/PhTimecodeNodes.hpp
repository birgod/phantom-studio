#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <map>
#include <memory>
#include <string>

// Events at a timecode: things that happen when a show's clock reaches a
// frame. Both read a Timecode sensor of a device (an LTC Reader, an Art-Net
// Timecode receiver) the way a Timecode Sensor node does.
//
// What a cue means depends on how the clock got there. Played through -- the
// code ran forward across it -- it fires. Jumped to -- the operator located
// the tape, the code was absent and came back elsewhere -- it does not fire,
// since playing a cue that was skipped over is rarely what anyone wants (a
// pyro, a door). What is in effect still follows the jump, so a node that
// shows the current cue is right after a locate.

// Fires once when the clock plays through `at`.
class PH_API PhAtTimecodeNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAtTimecodeNode();
  ~PhAtTimecodeNode() override;

  // "01:00:10:00"; read at the code's rate.
  const std::string &at() const;
  void setAt(const std::string &at);
  // Frames past `at` that a jump may land in and still fire: a locate to just
  // after a cue counts as reaching it. 0, only playing through fires.
  int window() const;
  void setWindow(int frames);

  void process() override;
};

// A cue list on a timecode: each row a timecode and the cue it starts. Says
// which cue the clock is in, fires `fired` when one is played into and
// `changed` whenever the cue in effect changes (a locate too).
class PH_API PhTimecodeCuesNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimecodeCuesNode();
  ~PhTimecodeCuesNode() override;

  // Timecode -> cue name. Rows whose key is not a timecode at the code's rate
  // are left out and said so in `error`.
  std::map<std::string, std::string> cues() const;
  void setCues(const std::map<std::string, std::string> &cues);

  void process() override;
};

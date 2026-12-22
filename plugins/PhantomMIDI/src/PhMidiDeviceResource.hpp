#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhMidi.hpp"

#include <memory>
#include <optional>
#include <string>

class PhMidiPorts;

// A MIDI controller, keyboard or instrument: a port to listen to, a port to
// play, or both, chosen by name. Unplugged, it waits, and goes on when it is
// back.
//
// What it hears are two sensors:
//   "Midi"      every channel message (PhMidiFrame), with a history, so that a
//               quick tap between two frames is not missed
//   "Timecode"  MIDI timecode, the same as an LTC Reader's: the timecode nodes
//               and a chasing timeline take either
//
// Where each knob was last heard to be is kept, for whoever starts to look
// later: MIDI has no way to ask. A key held as the port goes away is let go,
// on this side and on the instrument's.
class PhMidiDeviceResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMidiDeviceResource();
  ~PhMidiDeviceResource() override;

  // The port to listen to; empty for none.
  std::string input() const;
  void setInput(const std::string &name);
  // The port to play; empty for none.
  std::string output() const;
  void setOutput(const std::string &name);
  // The ports there are, one a line (PhMeta::OptionsMethod).
  std::string inputOptions() const;
  std::string outputOptions() const;

  // Hands a message to the output, in order, on the device's thread. False
  // while it has none open. From any thread.
  bool send(const PhMidiMessage &message);
  // For scripts and agents. Velocity and level are 0 to 1; a velocity of 0
  // lets the note go.
  bool sendNote(int channel, int note, float velocity);
  bool sendControl(int channel, int controller, float level);
  bool sendProgram(int channel, int program);

  // Where a Control, ChannelPressure or PitchBend was last heard to be.
  // Channel 0 is any: the latest of them. Empty when it never was.
  std::optional<float> heard(PhMidiType type, int channel, int number) const;
  // The same for a controller, for scripts: NaN when it never was.
  float control(int channel, int controller) const;

  // The last thing heard, in words: which knob is which.
  std::string lastMessage() const;
  std::string timecode() const;

  // Testing: ports other than the system's.
  void setPorts(std::shared_ptr<PhMidiPorts> ports);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};

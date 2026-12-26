#pragma once

#include <core/PhRef.hpp>
#include <core/PhTimecode.hpp>
#include <graph/nodes/device/PhSensorNode.hpp>
#include "PhMidi.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>

class PhMidiDeviceResource;

// What a MIDI Control node follows, and what a MIDI Send node sends.
enum class PhMidiControlKind : uint8_t {
  Controller,
  PitchBend,
  Pressure,
  KeyPressure,
  FineController, // two controllers, the second 32 above the first
  Registered,     // RPN
  NonRegistered,  // NRPN
};
enum class PhMidiSendKind : uint8_t {
  Note,
  Controller,
  PitchBend,
  Program,
  Pressure,
  KeyPressure,
  FineController,
  Registered,
  NonRegistered,
};

// What the nodes that listen share: only what is heard after they started
// counts, so a key pressed before a show does not start its first cue.
class PhMidiListenNode : public PhSensorNode {
public:
  PhMidiListenNode();

  // 1 to 16; 0 is any.
  int channel() const { return _channel; }
  void setChannel(int channel);
  // Takes on the next thing that is played or moved, and is off again.
  bool learn() const { return _learn; }
  void setLearn(bool learn);

  void onStart() override;

protected:
  // What came since the last step, oldest first.
  std::vector<PhMidiMessage> take();
  bool isChannel(const PhMidiMessage &message) const {
    return _channel == 0 || message.channel == _channel;
  }

private:
  int _channel = 0;
  bool _learn = false;
  int64_t _startNs = 0;
};

// A knob, a fader, a wheel or a pedal: "value" is where it is, from `minimum`
// to `maximum`, and `initial` until it is first moved (MIDI cannot be asked).
// "changed" fires on a step in which it moved.
class PhMidiControlNode : public PhMidiListenNode {
public:
  PhMidiControlNode();

  PhMidiControlKind kind() const { return _kind; }
  void setKind(PhMidiControlKind kind);
  int number() const { return _number; }
  void setNumber(int number);
  float minimum() const { return _minimum; }
  void setMinimum(float minimum);
  float maximum() const { return _maximum; }
  void setMaximum(float maximum);
  float initial() const { return _initial; }
  void setInitial(float initial);

  void onStart() override;
  void process() override;

private:
  PhMidiType type() const;

  PhMidiControlKind _kind = PhMidiControlKind::Controller;
  int _number = 1;
  float _minimum = 0.0f;
  float _maximum = 1.0f;
  float _initial = 0.0f;
  std::optional<float> _last; // heard here
};

// A key or a pad. With `note` set, "pressed" and "released" fire on the steps
// it was, both when it was tapped between two; "on" is whether it is held and
// "velocity" how hard it was last hit, 0 to 1.
//
// With `note` at -1 it is any key, and "number" says which: one press or
// release a step, in order, so that a chord is each of its notes.
class PhMidiNoteNode : public PhMidiListenNode {
public:
  PhMidiNoteNode();

  int note() const { return _note; }
  void setNote(int note);

  void onStart() override;
  void process() override;

private:
  int _note = -1;
  std::deque<PhMidiMessage> _waiting;
  int _number = -1;
  float _velocity = 0.0f;
  bool _on = false;
};

// Plays a device's output: `value` is sent when it changes, and again when
// "send" fires.
//   Note        above 0 the note is on, that hard; at 0 it is let go. It is
//               let go too when the graph stops.
//   Controller  0 to 1
//   PitchBend   0 to 1, 0.5 at rest
//   Program     `number` alone; value is not used
//   Pressure    0 to 1, and KeyPressure that of one key
//   the finer   0 to 1, in 16384 steps: a parameter's number is up to 16383
// The "number" input, when it has a value, is used in place of the property.
class PhMidiSendNode : public PhGraphNode {
public:
  PhMidiSendNode();
  ~PhMidiSendNode() override;

  PhRef<PhMidiDeviceResource> device() const;
  void setDevice(PhRef<PhMidiDeviceResource> device);
  PhMidiSendKind kind() const { return _kind; }
  void setKind(PhMidiSendKind kind);
  int channel() const { return _channel; }
  void setChannel(int channel);
  int number() const { return _number; }
  void setNumber(int number);

  void onStart() override;
  void onStop() override;
  void process() override;

private:
  std::optional<PhMidiMessage> wanted();
  void letGo();

  PhRef<PhMidiDeviceResource> _device;
  PhMidiSendKind _kind = PhMidiSendKind::Controller;
  int _channel = 1;
  int _number = 1;
  // What the device was last told; a note on is held until it is let go.
  std::optional<PhMidiMessage> _told;
  uint64_t _seenSend = 0;
};

// System exclusive messages, what an instrument has that no controller stands
// for: its settings, its patches, who it is. As hexadecimal, F0 to F7.
//
// "received" fires for each that begins as `match` does, one a step, and
// "bytes" is that message. "send" plays the `message` input, or the property
// while nothing is wired to it.
class PhMidiExclusiveNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMidiExclusiveNode();
  ~PhMidiExclusiveNode() override;

  const std::string &match() const;
  void setMatch(const std::string &match);
  const std::string &message() const;
  void setMessage(const std::string &message);

  void onStart() override;
  void process() override;
};

// Sends a timecode as MIDI timecode: that of a Timecode Generator, or any other
// that comes as text. It is sent evenly, however the graph steps.
class PhMidiTimecodeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMidiTimecodeNode();
  ~PhMidiTimecodeNode() override;

  PhRef<PhMidiDeviceResource> device() const;
  void setDevice(PhRef<PhMidiDeviceResource> device);
  PhTimecodeRate rate() const;
  void setRate(PhTimecodeRate rate);

  void onStop() override;
  void process() override;
};

#pragma once

#include <resource/device/PhControlDeviceResource.hpp>
#include "PhMidi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhAudioEventLog;
class PhMidiPorts;
class PhTimecode;

// A MIDI controller, keyboard or instrument: a port to listen to, a port to
// play, or both, chosen by name. Unplugged, it waits, and goes on when it is
// back.
//
// What it hears are three sensors:
//   "Midi"      every channel message (PhMidiFrame), with a history, so that a
//               quick tap between two frames is not missed
//   "Timecode"  MIDI timecode, the same as an LTC Reader's: the timecode nodes
//               and a chasing timeline take either
//   "SysEx"     system exclusive messages, whole (PhMidiBytesFrame)
//
// Notes also go to the mix by themselves, each at its moment and not at a
// frame of the picture (played, addScore). And the music can keep up with the
// clock an instrument sends, or an instrument with the music.
//
// Its controls, as an expression names them (PhControlDeviceResource): cc21, a
// knob of any channel, and cc21_ch3, that of channel 3; the same for bend,
// pressure, nrpn300 and rpn1; and note60, which is how hard the key is held
// down, and 0 when it is not.
//
// Where each knob was last heard to be is kept, for whoever starts to look
// later: MIDI has no way to ask. A key held as the port goes away is let go,
// on this side and on the instrument's.
class PhMidiDeviceResource : public PhControlDeviceResource {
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

  // The music (PhAudioServer::music) goes as the MIDI clock that is heard:
  // started, stopped, and as fast.
  bool followsClock() const;
  void setFollowsClock(bool follows);
  // The output is told where the music is. Not while it is followed from here.
  bool sendsClock() const;
  void setSendsClock(bool sends);

  // Hands a message to the output, in order, on the device's thread. False
  // while it has none open. From any thread.
  bool send(const PhMidiMessage &message);
  // For scripts and agents. Velocity and level are 0 to 1; a velocity of 0
  // lets the note go.
  bool sendNote(int channel, int note, float velocity);
  bool sendControl(int channel, int controller, float level);
  bool sendProgram(int channel, int program);
  // Any other message, as hexadecimal: "F0 7E 7F 06 01 F7". False too when it
  // is no message.
  bool sendBytes(const std::string &hex);
  // MIDI timecode: it was at `label` at `timeNs` (PhHostClock), and runs or
  // stands. Told as often as one likes, it is sent evenly.
  void sendTimecode(const PhTimecode &label, bool isRunning, int64_t timeNs);

  // ── Notes, by the frame of the mix ────────────────────────────────────────

  // What is played on the input, with the frame it is to be heard at.
  std::shared_ptr<const PhAudioEventLog> played() const;
  // Plays what is written there on the output, each when its frame is heard;
  // on `channel`, or 0 for that of the note. Until it is removed, which lets
  // go of the notes that are on.
  void addScore(std::shared_ptr<const PhAudioEventLog> score, int channel = 0);
  void removeScore(const std::shared_ptr<const PhAudioEventLog> &score);

  // Where anything but a program was last heard to be; of a note, its velocity
  // while it is held.
  // Channel 0 is any: the latest of them. Empty when it never was.
  std::optional<float> heard(PhMidiType type, int channel, int number) const;
  // The same for a controller, for scripts: NaN when it never was.
  float control(int channel, int controller) const;

  bool hasControl(const std::string &name) const override;
  std::optional<double> controlValue(const std::string &name) const override;
  Moved lastMoved() const override;

  // The last thing heard, in words: which knob is which.
  std::string lastMessage() const;
  std::string timecode() const;

  // Testing: ports other than the system's.
  void setPorts(std::shared_ptr<PhMidiPorts> ports);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};

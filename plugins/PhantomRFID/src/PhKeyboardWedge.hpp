#pragma once

#include <device/rfid/PhRfidReader.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

// A keyboard-wedge reader: the cheap USB reader that types the card's number
// and presses Enter.
//
// It is neither a PC/SC reader nor a chip to be driven -- there is no protocol
// at all. The card arrives as keystrokes, which has two consequences worth
// knowing before reading any of this:
//
//   * ⚠️ It types into whatever window has focus. A card tapped while the
//     editor is open puts digits in whatever field the caret is in. The reader
//     therefore *grabs* the device, so the keystrokes stop reaching the
//     desktop while a scene is using it.
//   * ⚠️ It reports a tap, not a presence. Nothing in the stream says a card
//     is still on the reader, so a departure is a silence -- the same shape as
//     the RDM6300, and for the same reason.

// Keystrokes in, identities out.
//
// Digits accumulate until Enter; anything else is ignored, so a reader
// configured to emit a prefix or a trailing tab does not corrupt the value.
// Returns false until a complete line has arrived.
bool phWedgeTakeIdentity(std::string &buffer, char key, std::string &identity);

// Where keystrokes come from. Abstract so the decoding above is testable
// without an input device, which needs privileges this process may not have.
class PhWedgeSource {
public:
  virtual ~PhWedgeSource() = default;
  // Append the characters typed since the last call. False on a dead device.
  virtual bool drain(std::string &into) = 0;
};

// One evdev keyboard, held exclusively. Linux only: this is a kernel input
// device, and the equivalent elsewhere is a different mechanism entirely.
class PhEvdevWedgeSource : public PhWedgeSource {
public:
  explicit PhEvdevWedgeSource(std::string devicePath);
  ~PhEvdevWedgeSource() override;

  // Opens and grabs the device. False when it cannot be opened -- almost
  // always a permission: input devices are root:input, and this process is
  // usually neither.
  bool open();
  bool drain(std::string &into) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// Input devices that look like card readers rather than like keyboards.
//
// ⚠️ The name is the only signal there is, and getting it wrong means grabbing
// somebody's keyboard -- so the match is deliberately narrow and an explicit
// list in the settings is the way to add anything it misses.
struct PhWedgeCandidate {
  std::string path; // /dev/input/eventN
  std::string name; // as the kernel reports it
};
std::vector<PhWedgeCandidate> phFindWedgeCandidates();
// Whether a device name reads as a card reader. Exposed for the test, because
// "does this look like a keyboard" is the whole safety argument.
bool phWedgeNameLooksLikeAReader(const std::string &name);

class PhWedgeReader : public PhRfidReader {
public:
  explicit PhWedgeReader(std::unique_ptr<PhWedgeSource> source);
  ~PhWedgeReader() override;

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  // No memory: this reader hands over a number and nothing else.

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

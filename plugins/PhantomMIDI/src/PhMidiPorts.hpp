#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The MIDI ports of this computer, by names that stay the same: a port's
// number, and what the system adds to its name to tell it from the others,
// change with what else is plugged in. Two alike are "X" and "X (2)".
//
// Behind an interface so a test can put ports of its own there. Safe from any
// thread.
class PhMidiPorts {
public:
  // One message, whole, on the system's thread.
  using Receive = std::function<void(const uint8_t *bytes, size_t size)>;

  // Listening until it is destroyed.
  class Input {
  public:
    virtual ~Input() = default;
  };
  class Output {
  public:
    virtual ~Output() = default;
    // False, with why, when the port took nothing.
    virtual bool send(const std::vector<uint8_t> &bytes, std::string &why) = 0;
  };

  virtual ~PhMidiPorts() = default;
  virtual std::vector<std::string> inputs() = 0;
  virtual std::vector<std::string> outputs() = 0;
  // Null, with why, when it cannot be opened.
  virtual std::unique_ptr<Input>
  openInput(const std::string &name, Receive receive, std::string &why) = 0;
  virtual std::unique_ptr<Output> openOutput(const std::string &name,
                                             std::string &why) = 0;

  static std::shared_ptr<PhMidiPorts> ofSystem();

  // A system's port names as they are listed here: what it adds taken off, and
  // those that are then alike counted.
  static std::vector<std::string>
  stableNames(const std::vector<std::string> &names);
};

#include "PhMidiPorts.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <mutex>
#include <regex>
#include <utility>

#include <RtMidi.h>

namespace {

// What other programs see this one's ports as.
constexpr const char *kClient = "Phantom Studio";

#if defined(_WIN32)
constexpr RtMidi::Api kApi = RtMidi::WINDOWS_MM;
#elif defined(__APPLE__)
constexpr RtMidi::Api kApi = RtMidi::MACOSX_CORE;
#else
constexpr RtMidi::Api kApi = RtMidi::LINUX_ALSA;
#endif

// RtMidi throws, or with a callback set tells it instead: this keeps what it
// said, where a throw could end up on a thread of the system's.
class Errors {
public:
  void watch(RtMidi &midi) {
    midi.setErrorCallback(
        [](RtMidiError::Type type, const std::string &text, void *self) {
          if (type != RtMidiError::WARNING &&
              type != RtMidiError::DEBUG_WARNING)
            static_cast<Errors *>(self)->_text = text;
        },
        this);
  }
  std::string take() { return std::exchange(_text, {}); }

private:
  std::string _text;
};

std::vector<std::string> readNames(RtMidi &midi) {
  std::vector<std::string> names;
  const unsigned int count = midi.getPortCount();
  for (unsigned int i = 0; i < count; ++i)
    names.push_back(midi.getPortName(i));
  return names;
}

// The ports are read one by one, by number, and the numbers move when any
// program comes or goes meanwhile: a port that is there could be passed over,
// and be taken for unplugged. So they are read until two readings agree.
std::vector<std::string> namesOf(RtMidi &midi) {
  auto names = readNames(midi);
  for (int i = 0; i < 20; ++i) {
    auto again = readNames(midi);
    if (again == names)
      break;
    names = std::move(again);
  }
  return names;
}

// Our own, which ALSA lists like everyone's.
bool isOurs(const std::string &name) {
  return name.rfind(std::string(kClient) + ":", 0) == 0;
}

std::vector<std::string> listed(RtMidi &midi) {
  auto names = namesOf(midi);
  std::erase_if(names, isOurs);
  return PhMidiPorts::stableNames(names);
}

// Opens the port that is listed as `name`; `why` when it cannot.
bool open(RtMidi &midi, Errors &errors, const std::string &name, const char *as,
          std::string &why) {
  for (int i = 0; i < 20; ++i) {
    const auto system = namesOf(midi);
    std::vector<std::string> others;
    std::vector<unsigned int> numbers;
    for (unsigned int n = 0; n < system.size(); ++n)
      if (!isOurs(system[n])) {
        others.push_back(system[n]);
        numbers.push_back(n);
      }
    const auto names = PhMidiPorts::stableNames(others);
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) {
      why = std::format("'{}' is not plugged in.", name);
      return false;
    }
    errors.take();
    midi.openPort(numbers[static_cast<size_t>(it - names.begin())], as);
    // It is opened by number too: if the numbers moved, that may have been
    // another instrument's. (One's own port is of the other direction, and is
    // not among these.)
    if (namesOf(midi) != system) {
      midi.closePort();
      continue;
    }
    if (midi.isPortOpen())
      return true;
    const std::string said = errors.take();
    why = std::format("'{}' cannot be opened: another program may hold it{}{}.",
                      name, said.empty() ? "" : " -- ", said);
    return false;
  }
  why = "The system's MIDI ports keep changing.";
  return false;
}

class SystemInput final : public PhMidiPorts::Input {
public:
  explicit SystemInput(PhMidiPorts::Receive receive)
      : _receive(std::move(receive)), _midi(kApi, kClient) {
    _errors.watch(_midi);
    // System exclusive and timecode are wanted; active sensing is not.
    _midi.ignoreTypes(false, false, true);
    _midi.setCallback(
        [](double, std::vector<unsigned char> *bytes, void *self) {
          if (bytes && !bytes->empty())
            static_cast<SystemInput *>(self)->_receive(bytes->data(),
                                                       bytes->size());
        },
        this);
  }
  bool open(const std::string &name, std::string &why) {
    return ::open(_midi, _errors, name, "In", why);
  }

private:
  PhMidiPorts::Receive _receive;
  Errors _errors;
  RtMidiIn _midi; // last: its thread uses the others until it is gone
};

class SystemOutput final : public PhMidiPorts::Output {
public:
  SystemOutput() : _midi(kApi, kClient) { _errors.watch(_midi); }
  bool open(const std::string &name, std::string &why) {
    return ::open(_midi, _errors, name, "Out", why);
  }
  bool send(const std::vector<uint8_t> &bytes, std::string &why) override {
    _errors.take();
    _midi.sendMessage(bytes.data(), bytes.size());
    why = _errors.take();
    return why.empty();
  }

private:
  Errors _errors;
  RtMidiOut _midi;
};

class SystemPorts final : public PhMidiPorts {
public:
  std::vector<std::string> inputs() override { return list(_in); }
  std::vector<std::string> outputs() override { return list(_out); }

  std::unique_ptr<Input> openInput(const std::string &name, Receive receive,
                                   std::string &why) override {
    try {
      auto input = std::make_unique<SystemInput>(std::move(receive));
      if (input->open(name, why))
        return input;
    } catch (const RtMidiError &e) {
      why = std::format("No MIDI on this system: {}", e.getMessage());
    }
    return nullptr;
  }
  std::unique_ptr<Output> openOutput(const std::string &name,
                                     std::string &why) override {
    try {
      auto output = std::make_unique<SystemOutput>();
      if (output->open(name, why))
        return output;
    } catch (const RtMidiError &e) {
      why = std::format("No MIDI on this system: {}", e.getMessage());
    }
    return nullptr;
  }

private:
  // Kept between lists: each is a client of the system's sequencer.
  template <typename T> struct Lister {
    std::unique_ptr<T> midi;
    Errors errors;
  };
  template <typename T> std::vector<std::string> list(Lister<T> &lister) {
    std::lock_guard lock(_mutex);
    try {
      if (!lister.midi) {
        lister.midi = std::make_unique<T>(kApi, kClient);
        lister.errors.watch(*lister.midi);
      }
      return listed(*lister.midi);
    } catch (const RtMidiError &) {
      return {}; // no sequencer: no ports
    }
  }

  std::mutex _mutex;
  Lister<RtMidiIn> _in;
  Lister<RtMidiOut> _out;
};

} // namespace

std::shared_ptr<PhMidiPorts> PhMidiPorts::ofSystem() {
  return std::make_shared<SystemPorts>();
}

std::vector<std::string>
PhMidiPorts::stableNames(const std::vector<std::string> &names) {
  // RtMidi adds " <client>:<port>" with ALSA and " <number>" on Windows.
#if defined(_WIN32)
  static const std::regex added(R"( \d+$)");
#elif defined(__APPLE__)
  static const std::regex added(R"($^)");
#else
  static const std::regex added(R"( \d+:\d+$)");
#endif
  std::vector<std::string> out;
  std::map<std::string, int> seen;
  for (const std::string &name : names) {
    const std::string stable = std::regex_replace(name, added, "");
    const int count = ++seen[stable];
    out.push_back(count == 1 ? stable : std::format("{} ({})", stable, count));
  }
  return out;
}

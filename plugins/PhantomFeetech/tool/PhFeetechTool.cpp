// Setting Feetech servos up, outside the application: they come from the
// factory all with id 1, and a bus can only have one of each, so each is
// given its id alone on the bus before it is built into a robot.
//
//   PhFeetechTool ports
//   PhFeetechTool scan    <port>               every id that answers
//   PhFeetechTool set-id  <port> <from> <to>   the only servo on the bus
//   PhFeetechTool watch   <port> <id>...       positions, ten times a second
//   PhFeetechTool limp    <port> <id>...       torque off
//
// --baud <bps> for servos not at the factory's 1000000.

#include "PhStsBus.hpp"
#include <PhSerialPort.hpp>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {

using Result = PhStsBus::Result;

int usage() {
  std::fprintf(stderr,
               "usage: PhFeetechTool ports\n"
               "       PhFeetechTool scan   <port> [--baud <bps>]\n"
               "       PhFeetechTool set-id <port> <from> <to> [--baud <bps>]\n"
               "       PhFeetechTool watch  <port> <id>... [--seconds <s>] "
               "[--baud <bps>]\n"
               "       PhFeetechTool limp   <port> <id>... [--baud <bps>]\n");
  return 2;
}

bool number(const std::string &text, int &value) {
  const char *end = text.data() + text.size();
  const auto [at, error] = std::from_chars(text.data(), end, value);
  return error == std::errc() && at == end;
}

const char *describe(Result result) {
  switch (result) {
  case Result::Ok: return "ok";
  case Result::NoReply: return "no answer";
  case Result::Corrupt: return "garbled answer";
  case Result::Dead: return "port failed";
  }
  return "?";
}

int scan(PhStsBus &bus) {
  bus.setTimeout(std::chrono::milliseconds(10));
  int found = 0;
  for (int id = 0; id < kPhStsBroadcast; ++id) {
    uint16_t model = 0;
    const Result result = bus.read16(static_cast<uint8_t>(id),
                                     PhStsRegister::ModelNumber, model);
    if (result == Result::Dead) {
      std::fprintf(stderr, "the port failed\n");
      return 1;
    }
    if (result != Result::Ok)
      continue;
    ++found;
    std::vector<uint8_t> state;
    uint8_t mode = 0, torque = 0, delay = 0;
    bus.read8(static_cast<uint8_t>(id), PhStsRegister::OperatingMode, mode);
    bus.read8(static_cast<uint8_t>(id), PhStsRegister::TorqueEnable, torque);
    bus.read8(static_cast<uint8_t>(id), PhStsRegister::ReturnDelay, delay);
    uint8_t error = 0;
    if (bus.read(static_cast<uint8_t>(id), PhStsRegister::PresentPosition, 8,
                 state, &error) == Result::Ok) {
      const int position = phStsDecodeSigned(phStsWord(state[0], state[1]), 15);
      std::printf("id %3d  model %u  %s mode  at step %4d  %.1f V  %d C  "
                  "torque %s  delay %d us%s%s\n",
                  id, model, mode == 1 ? "velocity" : "position", position,
                  state[6] / 10.0, state[7], torque ? "on" : "off", delay * 2,
                  error ? "  ! " : "", phStsErrorText(error).c_str());
    } else {
      std::printf("id %3d  model %u\n", id, model);
    }
  }
  std::printf("%d servo%s answered\n", found, found == 1 ? "" : "s");
  return found > 0 ? 0 : 1;
}

int setId(PhStsBus &bus, int from, int to) {
  if (from < 0 || from >= kPhStsBroadcast || to < 0 || to >= kPhStsBroadcast) {
    std::fprintf(stderr, "ids are 0-253\n");
    return 2;
  }
  if (from == to) {
    std::printf("id %d already\n", to);
    return 0;
  }
  if (bus.ping(static_cast<uint8_t>(to)) == Result::Ok) {
    std::fprintf(stderr,
                 "a servo already answers as %d: two on the bus with one id "
                 "cannot be told apart\n",
                 to);
    return 1;
  }
  const Result result = bus.writeEeprom8(
      static_cast<uint8_t>(from), PhStsRegister::Id, static_cast<uint8_t>(to));
  if (result != Result::Ok) {
    std::fprintf(stderr, "servo %d: %s\n", from, describe(result));
    return 1;
  }
  if (bus.ping(static_cast<uint8_t>(to)) != Result::Ok) {
    std::fprintf(stderr, "written, but nothing answers as %d\n", to);
    return 1;
  }
  std::printf("servo %d is now %d\n", from, to);
  return 0;
}

int watch(PhStsBus &bus, const std::vector<uint8_t> &ids, int seconds) {
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  constexpr float kDegreesPerStep = 360.0f / kPhStsStepsPerTurn;
  while (std::chrono::steady_clock::now() < end) {
    std::map<uint8_t, std::vector<uint8_t>> data;
    if (bus.syncRead(PhStsRegister::PresentPosition, 4, ids, data) ==
        Result::Dead) {
      std::fprintf(stderr, "the port failed\n");
      return 1;
    }
    std::string line;
    for (const uint8_t id : ids) {
      const auto it = data.find(id);
      if (it == data.end()) {
        line += std::to_string(id) + ": ---        ";
        continue;
      }
      const int steps = phStsDecodeSigned(
          phStsWord(it->second[0], it->second[1]), 15);
      char cell[64];
      std::snprintf(cell, sizeof(cell), "%d: %4d (%6.1f deg)  ", id, steps,
                    (steps - 2048) * kDegreesPerStep);
      line += cell;
    }
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return 0;
}

int limp(PhStsBus &bus, const std::vector<uint8_t> &ids) {
  std::vector<std::pair<uint8_t, std::vector<uint8_t>>> off;
  for (const uint8_t id : ids)
    off.push_back({id, {0}});
  return bus.syncWrite(PhStsRegister::TorqueEnable, 1, off) ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  int baud = 1000000;
  int seconds = 10;
  for (size_t i = 0; i + 1 < args.size();) {
    int *option = args[i] == "--baud"      ? &baud
                  : args[i] == "--seconds" ? &seconds
                                           : nullptr;
    if (!option) {
      ++i;
      continue;
    }
    if (!number(args[i + 1], *option))
      return usage();
    args.erase(args.begin() + i, args.begin() + i + 2);
  }
  if (args.empty())
    return usage();

  const std::string &command = args[0];
  if (command == "ports") {
    for (const auto &port : PhSerialPort::listPorts())
      std::printf("%s\n", port.c_str());
    return 0;
  }
  if (args.size() < 2)
    return usage();

  std::vector<int> numbers;
  for (size_t i = 2; i < args.size(); ++i) {
    int value = 0;
    if (!number(args[i], value))
      return usage();
    numbers.push_back(value);
  }
  std::vector<uint8_t> ids;
  for (const int value : numbers) {
    if (value < 0 || value >= kPhStsBroadcast)
      return usage();
    ids.push_back(static_cast<uint8_t>(value));
  }

  PhStsSerialTransport transport;
  if (!transport.open(args[1], baud)) {
    std::fprintf(stderr, "%s will not open at %d bps (unplugged, or in use)\n",
                 args[1].c_str(), baud);
    return 1;
  }
  PhStsBus bus(transport);

  if (command == "scan" && numbers.empty())
    return scan(bus);
  if (command == "set-id" && numbers.size() == 2)
    return setId(bus, numbers[0], numbers[1]);
  if (command == "watch" && !ids.empty())
    return watch(bus, ids, seconds);
  if (command == "limp" && !ids.empty())
    return limp(bus, ids);
  return usage();
}

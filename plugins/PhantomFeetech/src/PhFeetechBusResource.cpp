#include "PhFeetechBusResource.hpp"
#include "PhFeetechServos.hpp"
#include "PhStsBus.hpp"
#include <PhLog.hpp>
#include <PhProcess.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
constexpr const char *kGuardProgram = "PhFeetechGuard.exe";
#else
constexpr const char *kGuardProgram = "PhFeetechGuard";
#endif

// Where this module is, so the guard is found beside it.
fs::path moduleDir() {
#if defined(_WIN32)
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&moduleDir), &self);
  wchar_t path[MAX_PATH * 4];
  const DWORD length = GetModuleFileNameW(self, path, MAX_PATH * 4);
  return fs::path(std::wstring(path, length)).parent_path();
#else
  Dl_info info{};
  dladdr(reinterpret_cast<void *>(&moduleDir), &info);
  return fs::path(info.dli_fname ? info.dli_fname : "").parent_path();
#endif
}

unsigned long thisProcess() {
#if defined(_WIN32)
  return GetCurrentProcessId();
#else
  return static_cast<unsigned long>(getpid());
#endif
}

// How long a bus that would not open waits before it is tried again.
constexpr auto kRetryInterval = std::chrono::seconds(1);

// Cycles in a row in which no servo answered before the bus is taken for gone
// (unplugged, powered off) and opened again.
constexpr int kSilentCycles = 25;

std::string listOf(const std::vector<uint8_t> &ids) {
  std::string text;
  for (const uint8_t id : ids)
    text += (text.empty() ? "" : ", ") + std::to_string(id);
  return text;
}

std::vector<uint8_t> word(int value) {
  return phStsBytes(phStsEncodeSigned(value, 15));
}

} // namespace

struct PhFeetechBusResource::Impl {
  // A listed servo and the actuator that stands for it.
  struct Entry {
    PhFeetechServo servo;
    std::shared_ptr<PhActuator> actuator;
  };

  // What the driver thread knows of a servo while the bus is open.
  struct Live {
    Entry entry;
    bool present = false; // answered when the bus opened
    bool torque = false;  // holding (told to, or found so)
    uint8_t error = 0;    // the last error byte it answered with
    // A wheel's steps counted on past the turn, from where the bus opened.
    int lastSteps = -1;
    long long turned = 0;
    // When a wheel's command last came, and whether it has stopped coming.
    uint64_t commands = 0;
    Clock::time_point commandedAt;
    bool expired = false;
  };

  PhFeetechBusResource *owner = nullptr;

  mutable std::mutex mutex;
  std::condition_variable_any wake; // the settings changed, or stop
  std::string port;
  int baud = 1000000;
  std::string servos;
  float rate = 100.0f;
  float commandTimeout = 0.5f;
  std::vector<Entry> entries;
  uint64_t revision = 0; // bumped when the bus must be opened again
  std::string status = "Not in use";
  std::map<uint8_t, int> steps; // where each servo was last read, for zeroing

  std::jthread loop;

  void start() {
    if (loop.joinable())
      return;
    loop = std::jthread([this](std::stop_token stop) { runLoop(stop); });
  }

  void stop() {
    if (!loop.joinable())
      return;
    loop.request_stop();
    wake.notify_all();
    loop.join();
    loop = {};
    setStatus("Not in use");
  }

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(mutex);
    status = std::move(text);
  }

  // ── Driver thread ──────────────────────────────────────────────────────

  // Ask after each listed servo and set it up as the list says.
  std::vector<Live> openServos(PhStsBus &bus, const std::vector<Entry> &list,
                               const std::string &where) {
    std::vector<Live> live;
    std::vector<uint8_t> missing;
    for (const Entry &entry : list) {
      Live servo{entry};
      uint16_t model = 0;
      if (bus.read16(entry.servo.id, PhStsRegister::ModelNumber, model) ==
          PhStsBus::Result::Ok) {
        servo.present = true;
        configure(bus, servo);
      } else {
        missing.push_back(entry.servo.id);
      }
      live.push_back(std::move(servo));
    }
    if (!missing.empty() && missing.size() < list.size())
      PH_LOG_WARN("Feetech: no answer on {} from servo {}", where,
                  listOf(missing));
    return live;
  }

  void configure(PhStsBus &bus, Live &servo) {
    const PhFeetechServo &s = servo.entry.servo;
    uint8_t value = 0;
    if (bus.read8(s.id, PhStsRegister::TorqueEnable, value) ==
        PhStsBus::Result::Ok)
      servo.torque = value != 0;

    const auto mode = static_cast<uint8_t>(s.velocity ? PhStsMode::Velocity
                                                      : PhStsMode::Position);
    if (bus.read8(s.id, PhStsRegister::OperatingMode, value) ==
            PhStsBus::Result::Ok &&
        value != mode) {
      // The mode is EEPROM, and not to be changed under load.
      if (servo.torque) {
        bus.write8(s.id, PhStsRegister::TorqueEnable, 0);
        servo.torque = false;
      }
      if (bus.writeEeprom8(s.id, PhStsRegister::OperatingMode, mode) ==
          PhStsBus::Result::Ok)
        PH_LOG_INFO("Feetech: servo {} ({}) set to {} mode", s.id, s.name,
                    s.velocity ? "velocity" : "position");
    }

    // Each answer waits this long first (500 us from the factory): a bus of
    // nine read every cycle spends milliseconds on nothing.
    if (bus.read8(s.id, PhStsRegister::ReturnDelay, value) ==
            PhStsBus::Result::Ok &&
        value != 0 &&
        bus.writeEeprom8(s.id, PhStsRegister::ReturnDelay, 0) ==
            PhStsBus::Result::Ok)
      PH_LOG_INFO("Feetech: servo {} ({}) answers without delay now", s.id,
                  s.name);

    // Left holding by whoever had it last: hold where it is, or stop, rather
    // than go on to a goal nobody here set.
    if (servo.torque) {
      uint16_t at = 0;
      if (s.velocity)
        bus.write16(s.id, PhStsRegister::GoalVelocity, 0);
      else if (bus.read16(s.id, PhStsRegister::PresentPosition, at) ==
               PhStsBus::Result::Ok)
        bus.write16(s.id, PhStsRegister::GoalPosition, at);
    }
  }

  void shutdown(PhStsBus &bus, const std::vector<Live> &live) {
    std::vector<uint8_t> wheels, all;
    for (const Live &servo : live) {
      if (!servo.present)
        continue;
      if (servo.entry.servo.velocity)
        wheels.push_back(servo.entry.servo.id);
      all.push_back(servo.entry.servo.id);
    }
    bus.stopAndLimp(wheels, all);
  }

  // A wheel whose non-zero command has not been renewed in `timeout` seconds
  // (0: never) has lost whoever was driving it. Its actuator keeps the target;
  // a new command takes up from there.
  bool expired(Live &servo, const PhActuator &actuator, float target,
               float timeout) {
    const auto now = Clock::now();
    if (const uint64_t count = actuator.commandCount();
        count != servo.commands) {
      servo.commands = count;
      servo.commandedAt = now;
      servo.expired = false;
    }
    if (servo.expired || timeout <= 0.0f || target == 0.0f ||
        std::chrono::duration<float>(now - servo.commandedAt).count() < timeout)
      return servo.expired;
    servo.expired = true;
    PH_LOG_WARN("Feetech: servo {} ({}) stopped: no command for {} s",
                servo.entry.servo.id, servo.entry.servo.name, timeout);
    return true;
  }

  // One cycle: goals out, positions in. False when the bus is gone.
  bool cycle(PhStsBus &bus, std::vector<Live> &live, int &silent,
             const std::string &where, double measured, float timeout) {
    std::vector<std::pair<uint8_t, std::vector<uint8_t>>> positions,
        velocities, holding;
    std::vector<uint8_t> ids, stopped;
    for (Live &servo : live) {
      if (!servo.present)
        continue;
      const PhFeetechServo &s = servo.entry.servo;
      ids.push_back(s.id);
      const PhActuator &actuator = *servo.entry.actuator;
      if (!actuator.hasTarget())
        continue;
      const float target = actuator.target();
      if (s.velocity) {
        const bool lost = expired(servo, actuator, target, timeout);
        if (lost)
          stopped.push_back(s.id);
        velocities.push_back(
            {s.id, word(lost ? 0 : s.stepsPerSecondFor(target))});
      } else
        positions.push_back({s.id, word(s.stepsFor(target))});
      if (!servo.torque) {
        holding.push_back({s.id, {1}}); // after its goal, so it goes there
        servo.torque = true;
      }
    }
    if (!bus.syncWrite(PhStsRegister::GoalPosition, 2, positions) ||
        !bus.syncWrite(PhStsRegister::GoalVelocity, 2, velocities) ||
        !bus.syncWrite(PhStsRegister::TorqueEnable, 1, holding))
      return false;

    std::map<uint8_t, std::vector<uint8_t>> data;
    std::map<uint8_t, uint8_t> errors;
    if (bus.syncRead(PhStsRegister::PresentPosition, 4, ids, data, &errors) ==
        PhStsBus::Result::Dead)
      return false;
    silent = data.empty() && !ids.empty() ? silent + 1 : 0;
    if (silent >= kSilentCycles)
      return false;

    std::map<uint8_t, int> read;
    std::vector<uint8_t> quiet;
    for (Live &servo : live) {
      if (!servo.present)
        continue;
      const PhFeetechServo &s = servo.entry.servo;
      const auto it = data.find(s.id);
      if (it == data.end()) {
        quiet.push_back(s.id);
        continue;
      }
      const auto &d = it->second;
      const int steps = phStsDecodeSigned(phStsWord(d[0], d[1]), 15);
      const int speed = phStsDecodeSigned(phStsWord(d[2], d[3]), 15);
      read[s.id] = steps;
      servo.entry.actuator->setFeedback(s.velocity ? s.speedOf(speed)
                                                   : s.angleOf(steps));
      if (s.velocity) {
        // Its position goes round 0..4095; between two reads a wheel turns
        // far less than half of that (3000 steps/s at 100 Hz is 30).
        if (servo.lastSteps >= 0) {
          int moved = steps - servo.lastSteps;
          if (moved > kPhStsStepsPerTurn / 2)
            moved -= kPhStsStepsPerTurn;
          else if (moved < -kPhStsStepsPerTurn / 2)
            moved += kPhStsStepsPerTurn;
          servo.turned += moved;
        }
        servo.lastSteps = steps;
        servo.entry.actuator->setPosition(s.turnOf(servo.turned));
      } else {
        servo.entry.actuator->setPosition(s.angleOf(steps));
      }
      const uint8_t error = errors[s.id];
      if (error != servo.error && error != 0)
        PH_LOG_WARN("Feetech: servo {} ({}): {}", s.id, s.name,
                    phStsErrorText(error));
      servo.error = error;
    }

    std::vector<uint8_t> absent;
    for (const Live &servo : live)
      if (!servo.present)
        absent.push_back(servo.entry.servo.id);
    std::string text = std::format("{}: {} of {} servos answering", where,
                                   read.size(), live.size());
    if (measured > 0.0)
      text += std::format(", {:.0f} cycles/s", measured);
    if (!absent.empty())
      text += "; not found: " + listOf(absent);
    if (!quiet.empty())
      text += "; not answering: " + listOf(quiet);
    if (!stopped.empty())
      text += "; stopped, no command: " + listOf(stopped);
    {
      std::lock_guard<std::mutex> lock(mutex);
      status = std::move(text);
      for (const auto &[id, at] : read)
        steps[id] = at;
    }
    return true;
  }

  void runLoop(std::stop_token stop) {
    std::unique_ptr<PhStsTransport> transport;
    std::unique_ptr<PhStsBus> bus;
    std::unique_ptr<PhProcess> guard;
    std::vector<Live> live;
    uint64_t openedRevision = 0;
    bool failing = false;
    int silent = 0;
    auto nextAttempt = Clock::time_point{};
    // The rate the bus actually keeps, over the last second or so: what
    // `rate` asks for is not what a slow adapter or a busy Pi delivers.
    int cycles = 0;
    double measured = 0.0;
    auto counting = Clock::now();

    const auto close = [&] {
      if (bus)
        shutdown(*bus, live);
      guard.reset();
      bus.reset();
      transport.reset();
      // What they were told is not what they are doing now: limp.
      for (Live &servo : live)
        servo.entry.actuator->reset();
      live.clear();
      {
        std::lock_guard<std::mutex> lock(mutex);
        steps.clear();
      }
      owner->setStreaming(false);
    };

    while (!stop.stop_requested()) {
      std::string where;
      int bps;
      float hz;
      float timeout;
      uint64_t wanted;
      std::vector<Entry> list;
      {
        std::lock_guard<std::mutex> lock(mutex);
        where = port;
        bps = baud;
        hz = std::clamp(rate, 1.0f, 1000.0f);
        timeout = commandTimeout;
        wanted = revision;
        list = entries;
      }
      const auto changed = [&] { return revision != wanted; };
      if (bus && wanted != openedRevision)
        close();

      if (!bus) {
        if (where.empty() || list.empty()) {
          setStatus(where.empty() ? "No port chosen" : "No servos listed");
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait(lock, stop, changed);
          continue;
        }
        if (Clock::now() < nextAttempt) {
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait_until(lock, stop, nextAttempt, changed);
          continue;
        }
        nextAttempt = Clock::now() + kRetryInterval;
        transport = owner->openTransport(where, bps);
        if (!transport) {
          if (!failing)
            PH_LOG_WARN("Feetech: {} will not open -- retrying every second",
                        where);
          failing = true;
          setStatus(std::format("{} will not open (unplugged, or in use)",
                                where));
          continue;
        }
        bus = std::make_unique<PhStsBus>(*transport);
        live = openServos(*bus, list, where);
        if (std::none_of(live.begin(), live.end(),
                         [](const Live &s) { return s.present; })) {
          if (!failing)
            PH_LOG_WARN("Feetech: no servo answers on {} at {} bps -- is the "
                        "servo power on? Retrying every second",
                        where, bps);
          failing = true;
          setStatus(std::format("{}: no servo answers at {} bps (power?)",
                                where, bps));
          live.clear();
          bus.reset();
          transport.reset();
          continue;
        }
        if (failing)
          PH_LOG_INFO("Feetech: bus on {} open", where);
        failing = false;
        openedRevision = wanted;
        silent = 0;
        cycles = 0;
        measured = 0.0;
        counting = Clock::now();
        std::vector<PhFeetechServo> present;
        for (const Live &servo : live)
          if (servo.present)
            present.push_back(servo.entry.servo);
        guard = owner->startGuard(where, bps, present);
        owner->setStreaming(true);
      }

      const auto began = Clock::now();
      if (const std::chrono::duration<double> span = began - counting;
          span.count() >= 1.0) {
        measured = cycles / span.count();
        cycles = 0;
        counting = began;
      }
      ++cycles;
      if (!cycle(*bus, live, silent, where, measured, timeout)) {
        PH_LOG_WARN("Feetech: lost the bus on {} -- retrying every second",
                    where);
        close();
        failing = true;
        nextAttempt = Clock::now() + kRetryInterval;
        setStatus(std::format("{}: lost (unplugged, or power off)", where));
        continue;
      }
      const auto period = std::chrono::duration_cast<Clock::duration>(
          std::chrono::duration<double>(1.0 / hz));
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_until(lock, stop, began + period, changed);
    }
    close();
  }
};

namespace {

// Every resource whose bus thread may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhFeetechBusResource::Impl>> g_live;

} // namespace

PhFeetechBusResource::PhFeetechBusResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhFeetechBusResource::~PhFeetechBusResource() { _impl->stop(); }

void PhFeetechBusResource::stopAll() {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    impl->stop();
}

std::string PhFeetechBusResource::getPort() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->port;
}

void PhFeetechBusResource::setPort(const std::string &port) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
    ++_impl->revision;
  }
  _impl->wake.notify_all();
  notifyPropertyChanged("port");
}

int PhFeetechBusResource::getBaud() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->baud;
}

void PhFeetechBusResource::setBaud(int baud) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->baud == baud)
      return;
    _impl->baud = baud;
    ++_impl->revision;
  }
  _impl->wake.notify_all();
  notifyPropertyChanged("baud");
}

std::string PhFeetechBusResource::getServos() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->servos;
}

void PhFeetechBusResource::setServos(const std::string &servos) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->servos == servos)
      return;
    _impl->servos = servos;
  }
  rebuild();
  notifyPropertyChanged("servos");
}

float PhFeetechBusResource::getRate() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->rate;
}

void PhFeetechBusResource::setRate(float hz) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->rate == hz)
      return;
    _impl->rate = hz;
  }
  notifyPropertyChanged("rate");
}

float PhFeetechBusResource::getCommandTimeout() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->commandTimeout;
}

void PhFeetechBusResource::setCommandTimeout(float seconds) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->commandTimeout == seconds)
      return;
    _impl->commandTimeout = seconds;
  }
  notifyPropertyChanged("commandTimeout");
}

std::string PhFeetechBusResource::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->status;
}

bool PhFeetechBusResource::captureZero() {
  std::string servos;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (!isStreaming() || _impl->steps.empty())
      return false;
    std::map<uint8_t, int> zeros;
    for (const auto &entry : _impl->entries) {
      const auto at = _impl->steps.find(entry.servo.id);
      if (!entry.servo.velocity && at != _impl->steps.end())
        zeros[entry.servo.id] = at->second;
    }
    if (zeros.empty())
      return false;
    servos = phFeetechSetZeros(_impl->servos, zeros);
  }
  PH_LOG_INFO("Feetech: zero set where each servo is now");
  setServos(servos);
  return true;
}

std::unique_ptr<PhStsTransport>
PhFeetechBusResource::openTransport(const std::string &port, int baud) {
  auto serial = std::make_unique<PhStsSerialTransport>();
  if (!serial->open(port, baud))
    return nullptr;
  return serial;
}

std::unique_ptr<PhProcess>
PhFeetechBusResource::startGuard(const std::string &port, int baud,
                                 const std::vector<PhFeetechServo> &servos) {
  const fs::path program = moduleDir() / kGuardProgram;
  std::vector<std::string> args{std::to_string(thisProcess()), port,
                                std::to_string(baud)};
  for (const PhFeetechServo &servo : servos)
    args.push_back((servo.velocity ? "w" : "") + std::to_string(servo.id));
  std::error_code missing;
  auto guard = std::make_unique<PhProcess>();
  if (!fs::exists(program, missing) || !guard->start(program.string(), args)) {
    PH_LOG_WARN("Feetech: {} will not start: if this program dies, wheels keep "
                "turning until their power is cut",
                program.string());
    return nullptr;
  }
  return guard;
}

void PhFeetechBusResource::stopDriver() { _impl->stop(); }

void PhFeetechBusResource::onEnable() { _impl->start(); }

void PhFeetechBusResource::onDisable() { _impl->stop(); }

void PhFeetechBusResource::rebuild() {
  std::vector<std::string> errors;
  const auto servos = phFeetechParseServos(getServos(), &errors);
  for (const auto &error : errors)
    PH_LOG_WARN("Feetech: servo list, {}", error);

  // An actuator that is still there keeps its object, so whoever holds it --
  // a robot in a running scene -- goes on commanding the servo; only its
  // range follows a new calibration.
  const auto previous = getActuators();
  std::vector<Impl::Entry> entries;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  constexpr float kMaxSpeed =
      kPhFeetechMaxSpeed * 2.0f * std::numbers::pi_v<float> /
      kPhStsStepsPerTurn;
  for (const PhFeetechServo &servo : servos) {
    const auto type =
        servo.velocity ? PhActuatorType::Velocity : PhActuatorType::Position;
    const PhActuatorRange range =
        servo.velocity ? PhActuatorRange{-kMaxSpeed, kMaxSpeed}
                       : PhActuatorRange{servo.lowest(), servo.highest()};
    std::shared_ptr<PhActuator> actuator;
    for (const auto &old : previous)
      if (old->name() == servo.name && old->type() == type)
        actuator = old;
    if (actuator)
      actuator->setRange(range);
    else
      actuator = std::make_shared<PhActuator>(type, servo.name, range);
    entries.push_back({servo, actuator});
    actuators.push_back(std::move(actuator));
  }
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->entries = std::move(entries);
    ++_impl->revision;
  }
  _impl->wake.notify_all();
  setActuators(std::move(actuators));
}

PH_REGISTRATION {
  PhType<PhFeetechBusResource>("FeetechBusResource")
      .module("Feetech")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "robot")
      .method("captureZero", &PhFeetechBusResource::captureZero)
      .property("port", &PhFeetechBusResource::getPort,
                &PhFeetechBusResource::setPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::Description,
            "The serial port of the servo bus adapter (COM3, /dev/ttyACM0).")
      .property("baud", &PhFeetechBusResource::getBaud,
                &PhFeetechBusResource::setBaud)
      .meta(PhMeta::Description,
            "The bus speed the servos are set to: 1000000 from the factory.")
      .property("servos", &PhFeetechBusResource::getServos,
                &PhFeetechBusResource::setServos)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One servo a line: <id> <name> [velocity] [reverse] "
            "[zero=<steps>] [min=<rad>] [max=<rad>]. The name is the "
            "actuator's -- a robot's joint name drives that joint. velocity "
            "makes it a wheel; reverse turns it the other way; zero is where "
            "its angle is 0 (captureZero sets it).")
      .property("rate", &PhFeetechBusResource::getRate,
                &PhFeetechBusResource::setRate)
      .meta(PhMeta::Description,
            "How often goals are sent and positions read, per second.")
      .property("commandTimeout", &PhFeetechBusResource::getCommandTimeout,
                &PhFeetechBusResource::setCommandTimeout)
      .meta(PhMeta::Description,
            "A wheel at speed whose command has not been renewed for this "
            "many seconds is stopped: whatever drove it has hung or gone. 0 "
            "lets it run on its last command.")
      .readonly_property("status", &PhFeetechBusResource::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What answered on the bus, what did not, and why not.");
}

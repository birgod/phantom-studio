#include "PhFeetechBusResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <device/actuator/PhJointStates.hpp>
#include <os/PhProcess.hpp>
#include <reflection/PhReflection.hpp>
#include "PhFeetechServos.hpp"
#include "PhStsBus.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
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

// Where a zeroed servo reads: the middle of its turn, so a joint goes half a
// turn either way before its reading wraps.
constexpr int kMiddle = kPhStsStepsPerTurn / 2;

// The homing offset that makes `raw` (the encoder, offset taken off) read as
// kMiddle: present = (raw - offset) mod 4096, the register holding +-2047.
int offsetToCentre(int raw) {
  int offset = raw - kMiddle;
  if (offset > 2047)
    offset -= kPhStsStepsPerTurn;
  else if (offset < -2047)
    offset += kPhStsStepsPerTurn;
  return std::clamp(offset, -2047, 2047);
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
  std::string port;
  int baud = 1000000;
  std::string servos;
  float rate = 100.0f;
  float commandTimeout = 0.5f;
  int acceleration = 0;
  float torqueLimit = 1.0f;
  std::vector<Entry> entries;
  std::map<uint8_t, int> steps; // where each servo was last read, for zeroing
  // Fault bits of the servos not sent goals, by id: kept across the bus
  // opening again, so only resetFaults() lets them move.
  std::map<uint8_t, uint8_t> latched;
  bool resetRequested = false;
  std::string faults;
  // captureZero(), taken up by the driver thread between two cycles. Done
  // stays until the bus opens again with the new list: until then the goals
  // would be in the old frame, so none are sent.
  enum class Zeroing { Idle, Asked, Done };
  Zeroing zeroing = Zeroing::Idle;
  bool zeroFailed = false;
  std::vector<uint8_t> zeroed; // the ids given a new offset
  std::condition_variable zeroingDone;
  std::shared_ptr<PhJointStateSensor> joints =
      std::make_shared<PhJointStateSensor>("Joints", 64);

  // How long cycles took over the last second, for the status.
  struct Timing {
    double rate = 0.0;   // cycles a second
    double meanMs = 0.0; // a cycle's exchange
    double maxMs = 0.0;
  };

  void lost(std::string why) { owner->statusReporter().error(std::move(why)); }

  // ── Driver thread ──────────────────────────────────────────────────────

  // Ask after each listed servo and set it up as the list says.
  std::vector<Live> openServos(PhStsBus &bus, const std::vector<Entry> &list,
                               const std::string &where) {
    std::vector<Live> live;
    std::vector<uint8_t> missing;
    float limit;
    {
      std::lock_guard<std::mutex> lock(mutex);
      limit = torqueLimit;
    }
    for (const Entry &entry : list) {
      Live servo{entry};
      uint16_t model = 0;
      if (bus.read16(entry.servo.id, PhStsRegister::ModelNumber, model) ==
          PhStsBus::Result::Ok) {
        servo.present = true;
        configure(bus, servo, limit);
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

  void configure(PhStsBus &bus, Live &servo, float torqueLimit) {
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

    // RAM: back to the most at every power-up.
    const float most = std::clamp(s.torque.value_or(torqueLimit), 0.0f, 1.0f);
    const auto wanted = static_cast<uint16_t>(std::lround(most * 1000.0f));
    uint16_t limit = 0;
    if (bus.read16(s.id, PhStsRegister::TorqueLimit, limit) ==
            PhStsBus::Result::Ok &&
        limit != wanted)
      bus.write16(s.id, PhStsRegister::TorqueLimit, wanted);

    // A servo pushing past its overload torque for long gives way: a gripper
    // squeezing at its limit lets go of what it carries partway. One set
    // (LeRobot sets grippers to 25 %) below the asked-for limit is raised.
    const auto percent = static_cast<uint8_t>(std::ceil(most * 100.0f));
    if (s.torque &&
        bus.read8(s.id, PhStsRegister::OverloadTorque, value) ==
            PhStsBus::Result::Ok &&
        value < percent &&
        bus.writeEeprom8(s.id, PhStsRegister::OverloadTorque, percent) ==
            PhStsBus::Result::Ok)
      PH_LOG_INFO("Feetech: servo {} ({}) gives way above {} % now, not {} %",
                  s.id, s.name, percent, value);

    // EEPROM, so only those the list sets, and only when they differ.
    const std::pair<uint8_t, std::optional<uint8_t>> gains[] = {
        {PhStsRegister::PGain, s.p},
        {PhStsRegister::DGain, s.d},
        {PhStsRegister::IGain, s.i}};
    for (const auto &[address, gain] : gains)
      if (gain && bus.read8(s.id, address, value) == PhStsBus::Result::Ok &&
          value != *gain &&
          bus.writeEeprom8(s.id, address, *gain) == PhStsBus::Result::Ok)
        PH_LOG_INFO("Feetech: servo {} ({}) gain at register {} set to {}",
                    s.id, s.name, address, *gain);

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

  // Each position servo's homing offset set so where it is now reads
  // kMiddle. Its torque goes off first -- a goal held in the old frame is
  // another pose in the new one -- and its actuator limp, until commanded
  // again.
  void rezero(PhStsBus &bus, std::vector<Live> &live) {
    std::vector<uint8_t> ids;
    bool failed = false;
    for (Live &servo : live) {
      const PhFeetechServo &s = servo.entry.servo;
      if (!servo.present || s.velocity)
        continue;
      uint16_t offset = 0, present = 0;
      if (bus.read16(s.id, PhStsRegister::HomingOffset, offset) !=
              PhStsBus::Result::Ok ||
          bus.read16(s.id, PhStsRegister::PresentPosition, present) !=
              PhStsBus::Result::Ok) {
        failed = true;
        continue;
      }
      const int raw =
          (present + phStsDecodeSigned(offset, 11) + kPhStsStepsPerTurn) %
          kPhStsStepsPerTurn;
      const int wanted = offsetToCentre(raw);
      bus.write8(s.id, PhStsRegister::TorqueEnable, 0);
      servo.torque = false;
      servo.entry.actuator->reset();
      // Read back rather than trust the answer: a servo storing its offset
      // answers late, after the write has taken.
      const uint16_t encoded = phStsEncodeSigned(wanted, 11);
      bus.writeEeprom16(s.id, PhStsRegister::HomingOffset, encoded);
      uint16_t stored = 0;
      bool took = false;
      for (int attempt = 0; attempt < 5 && !took; ++attempt) {
        if (attempt > 0)
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        took = bus.read16(s.id, PhStsRegister::HomingOffset, stored) ==
                   PhStsBus::Result::Ok &&
               stored == encoded;
      }
      uint8_t lock = 0;
      if (bus.read8(s.id, PhStsRegister::Lock, lock) == PhStsBus::Result::Ok &&
          lock == 0)
        bus.write8(s.id, PhStsRegister::Lock, 1);
      if (!took) {
        failed = true;
        continue;
      }
      PH_LOG_INFO("Feetech: servo {} ({}) zeroed (homing offset {})", s.id,
                  s.name, wanted);
      ids.push_back(s.id);
    }
    std::lock_guard<std::mutex> lock(mutex);
    zeroed = std::move(ids);
    zeroFailed = failed;
    zeroing = Zeroing::Done;
    zeroingDone.notify_all();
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

  // One cycle: positions and state in, goals out. False when the bus is gone.
  bool cycle(PhStsBus &bus, std::vector<Live> &live, int &silent,
             const std::string &where, const Timing &timing, float timeout,
             uint8_t accel) {
    std::map<uint8_t, uint8_t> faulted;
    Zeroing zeroState;
    {
      std::lock_guard<std::mutex> lock(mutex);
      zeroState = zeroing;
    }
    if (zeroState == Zeroing::Asked)
      rezero(bus, live);
    {
      std::lock_guard<std::mutex> lock(mutex);
      zeroState = zeroing;
      if (resetRequested) {
        if (!latched.empty())
          PH_LOG_INFO("Feetech: faults reset, servos commanded again");
        latched.clear();
        resetRequested = false;
      }
      faulted = latched;
    }

    // Read first, then send: a goal clears a servo's overload and overcurrent
    // flags, so one sent before the read would hide a fault raised since the
    // last cycle.
    std::vector<uint8_t> ids;
    for (const Live &servo : live)
      if (servo.present)
        ids.push_back(servo.entry.servo.id);

    std::map<uint8_t, std::vector<uint8_t>> data;
    std::map<uint8_t, uint8_t> errors;
    if (bus.syncRead(PhStsRegister::PresentPosition, kPhStsStateLength, ids,
                     data, &errors) == PhStsBus::Result::Dead)
      return false;
    silent = data.empty() && !ids.empty() ? silent + 1 : 0;
    if (silent >= kSilentCycles)
      return false;

    constexpr auto at = [](uint8_t address) {
      return address - PhStsRegister::PresentPosition;
    };
    PhJointStateFrame frame;
    std::map<uint8_t, int> read;
    std::vector<uint8_t> quiet;
    for (Live &servo : live) {
      if (!servo.present)
        continue;
      const PhFeetechServo &s = servo.entry.servo;
      const auto it = data.find(s.id);
      if (it == data.end() || it->second.size() < kPhStsStateLength) {
        quiet.push_back(s.id);
        continue;
      }
      const auto &d = it->second;
      const auto word16 = [&](uint8_t address, int signBit) {
        const int i = at(address);
        return phStsDecodeSigned(phStsWord(d[i], d[i + 1]), signBit);
      };
      const int steps = word16(PhStsRegister::PresentPosition, 15);
      const int speed = word16(PhStsRegister::PresentVelocity, 15);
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
      if (const uint8_t fault = error & PhStsError::Any) {
        if (!faulted.contains(s.id))
          PH_LOG_ERROR("Feetech: servo {} ({}) {}: no goals until the faults "
                       "are reset",
                       s.id, s.name, phStsErrorText(fault));
        faulted[s.id] |= fault;
      }

      // The servo's sense of turning, the joint's units.
      const float sense = s.reversed ? -1.0f : 1.0f;
      const PhActuator &actuator = *servo.entry.actuator;
      PhJointState joint;
      joint.name = s.name;
      joint.position = s.velocity ? s.turnOf(servo.turned) : s.angleOf(steps);
      joint.velocity = s.speedOf(speed);
      if (actuator.hasTarget() && !faulted.contains(s.id))
        joint.goal = actuator.target();
      joint.load = sense * word16(PhStsRegister::PresentLoad, 10) / 1000.0f;
      joint.voltage = d[at(PhStsRegister::PresentVoltage)] * kPhStsVoltsPerUnit;
      joint.temperature = d[at(PhStsRegister::PresentTemperature)];
      joint.current =
          sense * word16(PhStsRegister::PresentCurrent, 15) * kPhStsAmpsPerUnit;
      if (const auto f = faulted.find(s.id); f != faulted.end())
        joint.fault = f->second;
      frame.joints.push_back(std::move(joint));
    }
    std::vector<std::pair<uint8_t, std::vector<uint8_t>>> positions, velocities,
        holding, limp;
    std::vector<uint8_t> stopped;
    for (Live &servo : live) {
      if (!servo.present)
        continue;
      const PhFeetechServo &s = servo.entry.servo;
      const PhActuator &actuator = *servo.entry.actuator;
      // Let go of (a supervisor damping the robot): limp, a wheel stopped
      // first.
      if (actuator.released()) {
        if (servo.torque) {
          if (s.velocity)
            velocities.push_back({s.id, word(0)});
          limp.push_back({s.id, {0}});
          servo.torque = false;
        }
        continue;
      }
      // A faulted servo's protection is undone by its next goal: none.
      if (!actuator.hasTarget() || faulted.contains(s.id) ||
          zeroState == Zeroing::Done)
        continue;
      const float target = actuator.target();
      if (s.velocity) {
        const bool lost = expired(servo, actuator, target, timeout);
        if (lost)
          stopped.push_back(s.id);
        velocities.push_back(
            {s.id, word(lost ? 0 : s.stepsPerSecondFor(target))});
        if (!servo.torque) {
          holding.push_back({s.id, {1}}); // after its goal, so it goes there
          servo.torque = true;
        }
      } else {
        // Torque, acceleration and goal in one span: one packet a cycle, and
        // a servo told to hold goes where it is told.
        std::vector<uint8_t> span{1, accel};
        const auto goal = word(s.stepsFor(target));
        span.insert(span.end(), goal.begin(), goal.end());
        positions.push_back({s.id, std::move(span)});
        servo.torque = true;
      }
    }
    if (!bus.syncWrite(PhStsRegister::TorqueEnable, 4, positions) ||
        !bus.syncWrite(PhStsRegister::GoalVelocity, 2, velocities) ||
        !bus.syncWrite(PhStsRegister::TorqueEnable, 1, holding) ||
        !bus.syncWrite(PhStsRegister::TorqueEnable, 1, limp))
      return false;

    joints->publish(std::move(frame));

    std::string faultText;
    for (const auto &[id, bits] : faulted) {
      const auto named = std::find_if(live.begin(), live.end(), [&](auto &l) {
        return l.entry.servo.id == id;
      });
      faultText +=
          std::format("{}{} {}: {}", faultText.empty() ? "" : "\n", id,
                      named == live.end() ? "" : named->entry.servo.name,
                      phStsErrorText(bits));
    }

    std::vector<uint8_t> absent;
    for (const Live &servo : live)
      if (!servo.present)
        absent.push_back(servo.entry.servo.id);
    std::string text = std::format("{}: {} of {} servos answering", where,
                                   read.size(), live.size());
    if (timing.rate > 0.0)
      text += std::format(", {:.0f} cycles/s, {:.1f} ms each (at most {:.1f})",
                          timing.rate, timing.meanMs, timing.maxMs);
    if (!absent.empty())
      text += "; not found: " + listOf(absent);
    if (!quiet.empty())
      text += "; not answering: " + listOf(quiet);
    if (!stopped.empty())
      text += "; stopped, no command: " + listOf(stopped);
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (const auto &[id, step] : read)
        steps[id] = step;
      // A reset asked for during this cycle wins over what it found.
      if (!resetRequested)
        latched = faulted;
      faults = faultText;
    }
    if (!faulted.empty()) {
      std::string oneLine = faultText;
      std::replace(oneLine.begin(), oneLine.end(), '\n', ';');
      owner->statusReporter().error(
          text + "; faulted, not commanded until reset: " + oneLine,
          {"resetFaults"});
    } else if (!absent.empty() || !quiet.empty() || !stopped.empty())
      owner->statusReporter().warning(std::move(text));
    else
      owner->statusReporter().ok(std::move(text));
    return true;
  }
};

namespace {

using Clock = std::chrono::steady_clock;

// The bus while it is open: a cycle commands every servo and reads where they
// are, at `rate`.
class BusDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhFeetechBusResource::Impl;

  BusDriver(Impl &impl, std::string where)
      : _impl(impl), _where(std::move(where)) {}

  ~BusDriver() override {
    if (bus)
      _impl.shutdown(*bus, live);
    guard.reset();
    bus.reset();
    transport.reset();
    // What they were told is not what they are doing now: limp.
    for (Impl::Live &servo : live)
      servo.entry.actuator->reset();
    std::lock_guard<std::mutex> lock(_impl.mutex);
    _impl.steps.clear();
  }

  std::string describe() const override {
    return std::format("Bus on {}", _where);
  }

  bool pump(std::chrono::milliseconds) override {
    const auto began = Clock::now();
    if (const std::chrono::duration<double> span = began - _counting;
        span.count() >= 1.0) {
      _timing = {_cycles / span.count(), _cycles ? _sumMs / _cycles : 0.0,
                 _maxMs};
      _cycles = 0;
      _sumMs = _maxMs = 0.0;
      _counting = began;
    }
    ++_cycles;
    // Read each cycle: they apply to the open bus.
    float hz, timeout;
    uint8_t accel;
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      hz = std::clamp(_impl.rate, 1.0f, 1000.0f);
      timeout = _impl.commandTimeout;
      accel = static_cast<uint8_t>(std::clamp(_impl.acceleration, 0, 254));
    }
    if (!_impl.cycle(*bus, live, _silent, _where, _timing, timeout, accel)) {
      _impl.lost(std::format("{}: lost (unplugged, or power off)", _where));
      return false;
    }
    const double ms =
        std::chrono::duration<double, std::milli>(Clock::now() - began).count();
    _sumMs += ms;
    _maxMs = std::max(_maxMs, ms);
    std::this_thread::sleep_until(began +
                                  std::chrono::duration_cast<Clock::duration>(
                                      std::chrono::duration<double>(1.0 / hz)));
    return true;
  }

  std::unique_ptr<PhStsTransport> transport;
  std::unique_ptr<PhStsBus> bus;
  std::unique_ptr<PhProcess> guard;
  std::vector<Impl::Live> live;

private:
  Impl &_impl;
  std::string _where;
  int _silent = 0;
  // The rate the bus actually keeps, over the last second or so: what `rate`
  // asks for is not what a slow adapter or a busy Pi delivers.
  int _cycles = 0;
  double _sumMs = 0.0, _maxMs = 0.0;
  Impl::Timing _timing;
  Clock::time_point _counting = Clock::now();
};

} // namespace

PhFeetechBusResource::PhFeetechBusResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->joints});
}

PhFeetechBusResource::~PhFeetechBusResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhFeetechBusResource::openDriver(std::string &why) {
  std::string where;
  int bps;
  std::vector<Impl::Entry> list;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    where = _impl->port;
    bps = _impl->baud;
    list = _impl->entries;
  }
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->zeroing = Impl::Zeroing::Idle;
  }
  if (where.empty() || list.empty()) {
    statusReporter().info(where.empty() ? "Choose the port the bus is on."
                                        : "List the servos on the bus.");
    return nullptr;
  }
  auto driver = std::make_unique<BusDriver>(*_impl, where);
  driver->transport = openTransport(where, bps);
  if (!driver->transport) {
    why = std::format("{} will not open (unplugged, or in use)", where);
    return nullptr;
  }
  driver->bus = std::make_unique<PhStsBus>(*driver->transport);
  driver->live = _impl->openServos(*driver->bus, list, where);
  if (std::none_of(driver->live.begin(), driver->live.end(),
                   [](const Impl::Live &s) { return s.present; })) {
    driver->live.clear();
    why = std::format("{}: no servo answers at {} bps (power?)", where, bps);
    return nullptr;
  }
  std::vector<PhFeetechServo> present;
  for (const Impl::Live &servo : driver->live)
    if (servo.present)
      present.push_back(servo.entry.servo);
  driver->guard = startGuard(where, bps, present);
  return driver;
}

std::string PhFeetechBusResource::port() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->port;
}

void PhFeetechBusResource::setPort(const std::string &port) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

int PhFeetechBusResource::baud() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->baud;
}

void PhFeetechBusResource::setBaud(int baud) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->baud == baud)
      return;
    _impl->baud = baud;
  }
  restartDriver();
  notifyPropertyChanged("baud");
}

std::string PhFeetechBusResource::servos() const {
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

float PhFeetechBusResource::rate() const {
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

float PhFeetechBusResource::commandTimeout() const {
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

int PhFeetechBusResource::acceleration() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->acceleration;
}

void PhFeetechBusResource::setAcceleration(int acceleration) {
  acceleration = std::clamp(acceleration, 0, 254);
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->acceleration == acceleration)
      return;
    _impl->acceleration = acceleration;
  }
  notifyPropertyChanged("acceleration");
}

float PhFeetechBusResource::torqueLimit() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->torqueLimit;
}

void PhFeetechBusResource::setTorqueLimit(float limit) {
  limit = std::clamp(limit, 0.0f, 1.0f);
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->torqueLimit == limit)
      return;
    _impl->torqueLimit = limit;
  }
  restartDriver(); // set on each servo as the bus opens
  notifyPropertyChanged("torqueLimit");
}

std::string PhFeetechBusResource::faults() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->faults;
}

bool PhFeetechBusResource::resetFaults() {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  if (!isStreaming()) {
    // Nothing cycles to take the request: clear it here.
    _impl->latched.clear();
    _impl->faults.clear();
    return false;
  }
  _impl->resetRequested = true;
  return true;
}

bool PhFeetechBusResource::captureZero() {
  std::string servos;
  bool failed;
  {
    std::unique_lock<std::mutex> lock(_impl->mutex);
    if (!isStreaming())
      return false;
    _impl->zeroing = Impl::Zeroing::Asked;
    // Taken up by the next cycle; a bus at 1 Hz is the slowest.
    _impl->zeroingDone.wait_for(lock, std::chrono::seconds(3), [&] {
      return _impl->zeroing != Impl::Zeroing::Asked;
    });
    if (_impl->zeroing != Impl::Zeroing::Done) {
      _impl->zeroing = Impl::Zeroing::Idle;
      return false;
    }
    std::map<uint8_t, int> zeros;
    for (const uint8_t id : _impl->zeroed)
      zeros[id] = kMiddle;
    servos = phFeetechSetZeros(_impl->servos, zeros);
    failed = _impl->zeroFailed;
  }
  PH_LOG_INFO("Feetech: zero set where each servo is now");
  // Opened again either way: goals wait for the bus to open on the new zeros.
  if (servos == this->servos())
    restartDriver();
  else
    setServos(servos);
  return !failed;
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

void PhFeetechBusResource::rebuild() {
  std::vector<std::string> errors;
  const auto servos = phFeetechParseServos(this->servos(), &errors);
  for (const auto &error : errors)
    PH_LOG_WARN("Feetech: servo list, {}", error);

  // An actuator that is still there keeps its object, so whoever holds it --
  // a robot in a running scene -- goes on commanding the servo; only its
  // range follows a new calibration.
  const auto previous = actuators();
  std::vector<Impl::Entry> entries;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  constexpr float kMaxSpeed = kPhFeetechMaxSpeed * 2.0f *
                              std::numbers::pi_v<float> / kPhStsStepsPerTurn;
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
  }
  restartDriver();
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
      .method("resetFaults", &PhFeetechBusResource::resetFaults)
      .meta(PhMeta::Description,
            "Send the faulted servos goals again, which clears their fault. "
            "For after the cause (a stall, heat, the supply) is dealt with.")
      .readonly_property("faults", &PhFeetechBusResource::faults)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The servos that faulted and are not sent goals, one a line.")
      .property("port", &PhFeetechBusResource::port,
                &PhFeetechBusResource::setPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::Description,
            "The serial port of the servo bus adapter (COM3, /dev/ttyACM0).")
      .property("baud", &PhFeetechBusResource::baud,
                &PhFeetechBusResource::setBaud)
      .meta(PhMeta::Description,
            "The bus speed the servos are set to: 1000000 from the factory.")
      .property("servos", &PhFeetechBusResource::servos,
                &PhFeetechBusResource::setServos)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One servo a line: <id> <name> [velocity] [reverse] "
            "[zero=<steps>] [min=<rad>] [max=<rad>] [ratio=<r>] [p=] [d=] "
            "[i=] [torque=<0-1>]. The name is the actuator's -- a robot's "
            "joint name drives "
            "that joint. velocity makes it a wheel; reverse turns it the other "
            "way; zero is where its angle is 0 (captureZero sets it); ratio "
            "is a transmission (the servo turns that many times the joint); "
            "p, d, i are the servo's own gains (EEPROM, written when they "
            "differ); torque is its most torque in place of torqueLimit (its "
            "overload protection raised to match).")
      .property("rate", &PhFeetechBusResource::rate,
                &PhFeetechBusResource::setRate)
      .meta(PhMeta::Description,
            "How often goals are sent and positions read, per second.")
      .property("commandTimeout", &PhFeetechBusResource::commandTimeout,
                &PhFeetechBusResource::setCommandTimeout)
      .meta(PhMeta::Description,
            "A wheel at speed whose command has not been renewed for this "
            "many seconds is stopped: whatever drove it has hung or gone. 0 "
            "lets it run on its last command.")
      .property("acceleration", &PhFeetechBusResource::acceleration,
                &PhFeetechBusResource::setAcceleration)
      .meta(PhMeta::Description,
            "How fast a position servo speeds up towards its goal, in 100 "
            "steps/s^2; 0 is as fast as it can.")
      .property("torqueLimit", &PhFeetechBusResource::torqueLimit,
                &PhFeetechBusResource::setTorqueLimit)
      .meta(PhMeta::Description,
            "The most torque each servo may use, 0 to 1 of what it can; set "
            "as the bus opens. A servo's own torque= in the list stands in "
            "its place.");
}

#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <memory>
#include <string>
#include <vector>

class PhProcess;
class PhStsTransport;
struct PhFeetechServo;

// A bus of Feetech serial servos (STS3215 and its kin) as a device: an
// actuator for each servo in its list, named as the list says -- a robot's
// joint names, so a robot in a scene follows them, or drives them, as it does
// its simulation (PhRobotComponent3d).
//
// While in use it owns the port and one thread, which at `rate`:
//   - sends every commanded servo its goal, all in one packet (with its torque
//     on and its acceleration, so a servo told to hold goes where it is told);
//   - reads where every servo is and how it is doing (load, voltage,
//     temperature, current), all in one exchange, as the actuators' feedback
//     (a position servo's angle, a wheel's speed) and position (a wheel's
//     angle too, counted on past a turn), and as a "Joints" sensor
//     (PhJointStateFrame) that a supervisor watches and a recorder logs.
//
// A servo that reports a fault (overload, overcurrent, overheated, voltage,
// angle sensor) is no longer sent goals: its own protection would be undone
// by the next goal, which clears the fault, a cycle later. It stays so -- also
// across the bus opening again -- until resetFaults().
// A servo is limp until it is first commanded, so loading a project does not
// throw an arm to some default; when the last user lets go the wheels stop
// and every servo goes limp. One that was holding when the bus opened (left on
// by another program) is told to hold where it is.
//
// On opening, each servo's operating mode is set to what the list says, and
// its answer delay to none (both EEPROM, written only when they differ). A
// port that will not open, or a bus where nothing answers, is tried again
// every second, logged once.
//
// A wheel keeps its last goal for as long as it has power. So a wheel at speed
// must be told again within `commandTimeout` or is stopped, which covers a
// commander that hangs or stops. And while the bus is open a small program
// waits beside it (tool/PhFeetechGuard.cpp): should this process die without
// closing the bus, that stops the wheels. The Pi or its USB going down still
// leaves them turning; only the servos' power stops those.
class PhFeetechBusResource : public PhDeviceResource {
public:
  // The driver thread and its state. Public so stopAll() can walk them;
  // opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhFeetechBusResource();
  ~PhFeetechBusResource() override;

  // The serial port of the bus adapter: COM3, /dev/ttyACM0, /dev/serial0.
  std::string getPort() const;
  void setPort(const std::string &port);

  // 1 Mbps unless the servos were set otherwise.
  int getBaud() const;
  void setBaud(int baud);

  // One servo a line (see PhFeetechServos.hpp):
  //   <id> <name> [velocity] [reverse] [zero=<steps>] [min=<rad>] [max=<rad>]
  std::string getServos() const;
  void setServos(const std::string &servos);

  // How often goals are sent and positions read, per second.
  float getRate() const;
  void setRate(float hz);

  // Seconds a wheel at speed runs on without a new command before it is
  // stopped. 0 lets it run on its last one.
  float getCommandTimeout() const;
  void setCommandTimeout(float seconds);

  // How fast a position servo speeds up towards its goal, in its units (100
  // steps/s^2 each); 0 is as fast as it can.
  int getAcceleration() const;
  void setAcceleration(int acceleration);

  // The most torque a servo may use, 0..1 of what it can: set on each servo
  // when the bus opens.
  float getTorqueLimit() const;
  void setTorqueLimit(float limit);

  // The servos that faulted and are not sent goals, one a line; empty when
  // none.
  std::string getFaults() const;
  // Send the faulted servos goals again (which clears their fault). For the
  // person or the supervisor that dealt with the cause. False when the bus is
  // not running.
  bool resetFaults();

  // Calibrate: where each position servo is now becomes its zero. Pose the
  // robot as its model is at zero -- limp, by hand -- and call this. Written
  // into the servo (its homing offset, EEPROM) so that it reads the middle of
  // its turn there, and zero=2048 into the list: a zero kept only in the list
  // could sit near the servo's 4095/0 seam, and a goal across the seam drives
  // the servo the long way round. The servos go limp and the bus opens again.
  // False when the bus is not running or a servo could not be written.
  bool captureZero();

protected:
  // Open the line to the servos. On the driver thread; null when it cannot be
  // opened now. Virtual so a test can put a virtual bus there.
  virtual std::unique_ptr<PhStsTransport> openTransport(const std::string &port,
                                                        int baud);

  // Start what stops `servos` should this process die, once the bus is up; it
  // is ended when the bus closes. Null when it cannot be started. Virtual so a
  // test's virtual bus goes without.
  virtual std::unique_ptr<PhProcess>
  startGuard(const std::string &port, int baud,
             const std::vector<PhFeetechServo> &servos);

  // The thread and the retries are the device's (PhDeviceResource); a derived
  // type's destructor calls stopDriver() first, since the thread calls
  // openTransport().
  std::unique_ptr<Driver> openDriver(std::string &why) override;

private:
  void rebuild();
};

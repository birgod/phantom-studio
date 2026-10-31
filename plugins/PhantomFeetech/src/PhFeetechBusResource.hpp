#pragma once

#include <PhDeviceResource.hpp>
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
//   - sends every commanded servo its goal, all in one packet;
//   - reads where every servo is, all in one exchange, as the actuators'
//     feedback (a position servo's angle, a wheel's speed) and position (a
//     wheel's angle too, counted on past a turn).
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

  // How the bus is doing: what answered, what did not, and why not.
  std::string getStatus() const;

  // Calibrate: where each position servo is now becomes its zero, written into
  // the list. Pose the robot as its model is at zero -- limp, by hand -- and
  // call this. False when the bus is not running.
  bool captureZero();

  // Stop every bus thread. The plugin calls this from finalize(): the threads
  // run its code, which is unmapped right after.
  static void stopAll();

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

  // Stop the thread now. A derived type's destructor calls this first, since
  // the thread calls openTransport().
  void stopDriver();

  void onEnable() override;
  void onDisable() override;

private:
  void rebuild();
};

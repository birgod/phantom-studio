#pragma once

#include "core/PhRef.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>
#include <vector>

// What a supervisor lets through to the robot.
enum class PhRobotSupervisorMode {
  // Every actuator let go: servos limp. Where a trip that cannot hold a pose
  // ends, and where a person starts.
  Damp,
  // Commands go through, inside the joints' ranges and their coupled limits.
  Active,
  // Commands are refused; the joints move to the hold pose (a sit) at a
  // gentle speed and stay there.
  Hold,
};

// Stands between whatever commands a robot -- a policy, a gamepad, a graph --
// and the devices that move it: one device offering the robot's actuators,
// gathered from several (a bus for the front legs, one for the rear), and
// watching that it is safe to pass commands on.
//
// It offers every actuator of its `devices` under the same name, and a
// "Joints" sensor with their joint states together. Commanded while Active, an
// actuator's command is clamped to its range and to the coupled limits (a
// joint's interval that depends on another's angle) and passed on at once.
//
// While it runs it watches, every cycle:
//   - the joint states of each device that reports them: a sample older than
//     `staleTimeout`, or more than `missedFrames` samples in a row missing a
//     joint, means the bus is gone -> Damp;
//   - a joint's fault bits (an overloaded servo the bus stopped commanding) ->
//     Hold, then Damp once there;
//   - temperature over `maxTemperature`, or the supply under `minCellVoltage`
//     a cell -> Hold, then Damp; warnings below those;
//   - while Active, no command for `commandTimeout` -> Hold;
//   - the body tilted past `maxTilt` (the `imu` source's gyro and
//     accelerometer together, PhGravityEstimate: a drop or an impact is not a
//     tilt) -> Damp: a fallen robot is not posed. Unless `standingUp`: a
//     stand-up behavior, asked for on purpose, works from a fallen pose.
// A trip is kept, with its reason, until clearTrip() -- which a person calls
// once the cause is gone -- and only then can it be made Active again.
// estop() is a trip too.
class PH_API PhRobotSupervisorResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRobotSupervisorResource();
  ~PhRobotSupervisorResource() override;

  // The devices that move the robot; their actuators are offered here.
  std::vector<std::shared_ptr<PhSensorSourceResource>> getDevices() const;
  void
  setDevices(const std::vector<std::shared_ptr<PhSensorSourceResource>> &devs);

  // A source with an IMU on the robot's body, for the tilt. Empty: no fall
  // detection.
  PhRef<PhSensorSourceResource> getImu() const;
  void setImu(PhRef<PhSensorSourceResource> imu);

  // Refused (and logged) while a trip stands: Active only after clearTrip().
  PhRobotSupervisorMode getMode() const;
  void setMode(PhRobotSupervisorMode mode);

  // The pose Hold moves to, one joint a line: "<name> <value>". A joint not
  // listed holds where it is.
  std::string getHoldPose() const;
  void setHoldPose(const std::string &pose);
  // How fast Hold moves each joint, rad/s (or m/s).
  float getHoldSpeed() const;
  void setHoldSpeed(float speed);

  // One row a line: "<joint> <other> <at> <min> <max>" -- with <joint> at
  // <at>, <other> is kept within [<min>, <max>]. Rows of the same pair are
  // interpolated in <at>, and held flat past the first and the last.
  std::string getCoupledLimits() const;
  void setCoupledLimits(const std::string &limits);

  float getCommandTimeout() const;
  void setCommandTimeout(float seconds);
  float getStaleTimeout() const;
  void setStaleTimeout(float seconds);
  int getMissedFrames() const;
  void setMissedFrames(int frames);
  float getWarnTemperature() const;
  void setWarnTemperature(float celsius);
  float getMaxTemperature() const;
  void setMaxTemperature(float celsius);
  // The supply's cells in series (3 for a 3S pack); 0: no voltage checks.
  int getCells() const;
  void setCells(int cells);
  float getWarnCellVoltage() const;
  void setWarnCellVoltage(float volts);
  float getMinCellVoltage() const;
  void setMinCellVoltage(float volts);
  // Above this the supply is the wrong pack (a warning).
  float getMaxVoltage() const;
  void setMaxVoltage(float volts);
  // Degrees from upright.
  float getMaxTilt() const;
  void setMaxTilt(float degrees);
  // While set, a tilt past maxTilt is not a trip, and does not keep a tilt
  // trip from clearing: the robot is getting up from a fall on purpose. Every
  // other trip stands. Whoever stands the robot up sets it for that and
  // clears it once up (or given up); not saved.
  bool getStandingUp() const;
  void setStandingUp(bool standingUp);

  // Why it tripped; empty when it has not.
  std::string getTrip() const;
  // What it warns of now, short of a trip (a servo over warnTemperature, the
  // supply under warnCellVoltage a cell or over maxVoltage), ", " between;
  // empty for nothing. A behavior shows it (a pad's rumble).
  std::string getWarnings() const;
  // Trip now: everything limp.
  void estop();
  // Forget the trip, into Hold. False (the trip kept) while its cause still
  // holds.
  bool clearTrip();

protected:
  // The devices' actuators again: a bus loaded after this, or whose servo list
  // changed, is offered as it is now.
  void onEnable() override;
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override;

private:
  void rebuild();
};
